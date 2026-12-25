// SPDX-License-Identifier: GPL-2.0
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/ctype.h>
#include <linux/leds.h>
#include <linux/blkdev.h>
#include <linux/blk-mq.h>
#include <linux/kprobes.h>
#include <linux/slab.h>
#include <linux/list.h>
#include <linux/spinlock.h>
#include <linux/workqueue.h>
#include <linux/rculist.h>
#include <linux/fs.h>

#define BLINK_DELAY_MS 30

struct blkdev_trig_entry {
	struct list_head list;
	struct rcu_head rcu;
	char disk_name[DISK_NAME_LEN];
	char trig_name[DISK_NAME_LEN + 8];
	struct led_trigger trig;
};

enum work_action {
	ACTION_ADD,
	ACTION_DEL,
};

struct blkdev_work {
	struct work_struct work;
	enum work_action action;
	char disk_name[DISK_NAME_LEN];
};

static LIST_HEAD(trig_list);
static DEFINE_SPINLOCK(trig_lock);
static struct workqueue_struct *blkdev_wq;

static void blkdev_entry_free_rcu(struct rcu_head *rcu)
{
	struct blkdev_trig_entry *entry = container_of(rcu, struct blkdev_trig_entry, rcu);
	kfree(entry);
}

static bool is_whole_disk(const char *name)
{
	/* Ignore partitions like sda1 or nvme0n1p1 */
	size_t len = strlen(name);
	if (len == 0)
		return false;

	if (strncmp(name, "nvme", 4) == 0) {
		const char *p = strrchr(name, 'p');
		if (p && p > name + 4 && isdigit(*(p + 1)))
			return false;
		return true;
	}

	if (strncmp(name, "sd", 2) == 0 || strncmp(name, "hd", 2) == 0 || strncmp(name, "vd", 2) == 0) {
		if (isdigit(name[len - 1]))
			return false;
		return true;
	}

	return false;
}

static void blkdev_work_handler(struct work_struct *w)
{
	struct blkdev_work *bw = container_of(w, struct blkdev_work, work);
	struct blkdev_trig_entry *entry, *tmp;
	unsigned long flags;
	bool exists = false;

	if (!is_whole_disk(bw->disk_name))
		goto out;

	if (bw->action == ACTION_ADD) {
		spin_lock_irqsave(&trig_lock, flags);
		list_for_each_entry(entry, &trig_list, list) {
			if (strcmp(entry->disk_name, bw->disk_name) == 0) {
				exists = true;
				break;
			}
		}
		spin_unlock_irqrestore(&trig_lock, flags);

		if (exists)
			goto out;

		entry = kzalloc(sizeof(*entry), GFP_KERNEL);
		if (!entry)
			goto out;

		strscpy(entry->disk_name, bw->disk_name, DISK_NAME_LEN);
		snprintf(entry->trig_name, sizeof(entry->trig_name), "blkdev-%s", bw->disk_name);
		entry->trig.name = entry->trig_name;

		if (led_trigger_register(&entry->trig) == 0) {
			spin_lock_irqsave(&trig_lock, flags);
			list_add_tail_rcu(&entry->list, &trig_list);
			spin_unlock_irqrestore(&trig_lock, flags);
			pr_info("ledtrig-blkdev: registered trigger %s\n", entry->trig_name);
		} else {
			kfree(entry);
		}
	} else if (bw->action == ACTION_DEL) {
		struct blkdev_trig_entry *to_remove = NULL;

		spin_lock_irqsave(&trig_lock, flags);
		list_for_each_entry_safe(entry, tmp, &trig_list, list) {
			if (strcmp(entry->disk_name, bw->disk_name) == 0) {
				list_del_rcu(&entry->list);
				to_remove = entry;
				break;
			}
		}
		spin_unlock_irqrestore(&trig_lock, flags);

		if (to_remove) {
			pr_info("ledtrig-blkdev: unregistering trigger %s\n", to_remove->trig_name);
			led_trigger_unregister(&to_remove->trig);
			call_rcu(&to_remove->rcu, blkdev_entry_free_rcu);
		}
	}

out:
	kfree(bw);
}

static void queue_disk_event(const char *name, enum work_action action)
{
	struct blkdev_work *bw;

	if (!blkdev_wq || !name || !is_whole_disk(name))
		return;

	bw = kmalloc(sizeof(*bw), GFP_ATOMIC);
	if (!bw)
		return;

	INIT_WORK(&bw->work, blkdev_work_handler);
	bw->action = action;
	strscpy(bw->disk_name, name, DISK_NAME_LEN);
	queue_work(blkdev_wq, &bw->work);
}

/* Kprobe 1: Flash LED on I/O completion */
static int handler_io_done(struct kprobe *p, struct pt_regs *regs)
{
	struct request *rq = (struct request *)regs_get_kernel_argument(regs, 0);
	struct gendisk *disk;
	struct blkdev_trig_entry *entry;

	if (!rq || !rq->q || !rq->q->disk)
		return 0;

	disk = rq->q->disk;

	rcu_read_lock();
	list_for_each_entry_rcu(entry, &trig_list, list) {
		if (strcmp(entry->disk_name, disk->disk_name) == 0) {
			led_trigger_blink_oneshot(&entry->trig, BLINK_DELAY_MS, BLINK_DELAY_MS, 0);
			break;
		}
	}
	rcu_read_unlock();

	return 0;
}

/* Kprobe 2: Detect hot-added disks */
static int handler_add_disk(struct kprobe *p, struct pt_regs *regs)
{
	struct gendisk *disk = (struct gendisk *)regs_get_kernel_argument(regs, 1);

	if (disk)
		queue_disk_event(disk->disk_name, ACTION_ADD);

	return 0;
}

/* Kprobe 3: Detect removed disks */
static int handler_del_gendisk(struct kprobe *p, struct pt_regs *regs)
{
	struct gendisk *disk = (struct gendisk *)regs_get_kernel_argument(regs, 0);

	if (disk)
		queue_disk_event(disk->disk_name, ACTION_DEL);

	return 0;
}

static struct kprobe kp_io = {
	.symbol_name = "blk_account_io_done",
	.pre_handler = handler_io_done,
};

static struct kprobe kp_add = {
	.symbol_name = "device_add_disk",
	.pre_handler = handler_add_disk,
};

static struct kprobe kp_del = {
	.symbol_name = "del_gendisk",
	.pre_handler = handler_del_gendisk,
};

/* Scan /sys/class/block at startup for already-attached drives */
struct scan_ctx {
	struct dir_context ctx;
};

static bool scan_block_actor(struct dir_context *ctx, const char *name, int namelen,
			     loff_t offset, u64 ino, unsigned int d_type)
{
	char disk_name[DISK_NAME_LEN];

	if (name[0] == '.' || namelen >= DISK_NAME_LEN)
		return true;

	memcpy(disk_name, name, namelen);
	disk_name[namelen] = '\0';

	if (is_whole_disk(disk_name))
		queue_disk_event(disk_name, ACTION_ADD);

	return true;
}

static void scan_existing_disks(void)
{
	struct file *dir;
	struct scan_ctx sctx = {
		.ctx.actor = scan_block_actor,
	};

	dir = filp_open("/sys/class/block", O_RDONLY | O_DIRECTORY, 0);
	if (!IS_ERR(dir)) {
		iterate_dir(dir, &sctx.ctx);
		filp_close(dir, NULL);
	}
}

static int __init ledtrig_blkdev_init(void)
{
	int ret;

	blkdev_wq = alloc_ordered_workqueue("ledtrig_blkdev_wq", 0);
	if (!blkdev_wq)
		return -ENOMEM;

	ret = register_kprobe(&kp_io);
	if (ret < 0) {
		pr_err("ledtrig-blkdev: failed to register kp_io: %d\n", ret);
		goto err_wq;
	}

	ret = register_kprobe(&kp_add);
	if (ret < 0) {
		pr_err("ledtrig-blkdev: failed to register kp_add: %d\n", ret);
		goto err_io;
	}

	ret = register_kprobe(&kp_del);
	if (ret < 0) {
		pr_err("ledtrig-blkdev: failed to register kp_del: %d\n", ret);
		goto err_add;
	}

	scan_existing_disks();
	pr_info("ledtrig-blkdev: dynamic block LED trigger loaded\n");
	return 0;

err_add:
	unregister_kprobe(&kp_add);
err_io:
	unregister_kprobe(&kp_io);
err_wq:
	destroy_workqueue(blkdev_wq);
	return ret;
}

static void __exit ledtrig_blkdev_exit(void)
{
	struct blkdev_trig_entry *entry, *tmp;
	unsigned long flags;

	unregister_kprobe(&kp_del);
	unregister_kprobe(&kp_add);
	unregister_kprobe(&kp_io);

	flush_workqueue(blkdev_wq);
	destroy_workqueue(blkdev_wq);

	spin_lock_irqsave(&trig_lock, flags);
	list_for_each_entry_safe(entry, tmp, &trig_list, list) {
		list_del_rcu(&entry->list);
		spin_unlock_irqrestore(&trig_lock, flags);
		led_trigger_unregister(&entry->trig);
		synchronize_rcu();
		kfree(entry);
		spin_lock_irqsave(&trig_lock, flags);
	}
	spin_unlock_irqrestore(&trig_lock, flags);

	pr_info("ledtrig-blkdev: unloaded\n");
}

module_init(ledtrig_blkdev_init);
module_exit(ledtrig_blkdev_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("OpenWrt Custom");
MODULE_DESCRIPTION("Dynamic per-block-device LED trigger with hotplug support");
