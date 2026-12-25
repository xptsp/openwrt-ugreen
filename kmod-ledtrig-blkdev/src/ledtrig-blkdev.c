// SPDX-License-Identifier: GPL-2.0
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/ctype.h>
#include <linux/leds.h>
#include <linux/blkdev.h>
#include <linux/blk-mq.h>
#include <linux/tracepoint.h>
#include <trace/events/block.h>
#include <linux/slab.h>
#include <linux/list.h>
#include <linux/spinlock.h>
#include <linux/rculist.h>
#include <linux/fs.h>
#include <linux/kobject.h>
#include <linux/sysfs.h>

#define BLINK_DELAY_MS 30

struct blkdev_trig_entry {
	struct list_head list;
	struct rcu_head rcu;
	char disk_name[DISK_NAME_LEN];
	char trig_name[DISK_NAME_LEN + 8];
	struct led_trigger trig;
};

static LIST_HEAD(trig_list);
static DEFINE_SPINLOCK(trig_lock);
static DEFINE_MUTEX(reg_mutex);
static struct kobject *blkdev_kobj;
static struct tracepoint *tp_rq_complete;

static void blkdev_entry_free_rcu(struct rcu_head *rcu)
{
	struct blkdev_trig_entry *entry = container_of(rcu, struct blkdev_trig_entry, rcu);
	kfree(entry);
}

static bool is_whole_disk(const char *name)
{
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

static int add_disk_trigger(const char *name)
{
	struct blkdev_trig_entry *entry;
	unsigned long flags;
	int ret = 0;

	if (!is_whole_disk(name))
		return -EINVAL;

	mutex_lock(&reg_mutex);

	spin_lock_irqsave(&trig_lock, flags);
	list_for_each_entry(entry, &trig_list, list) {
		if (strcmp(entry->disk_name, name) == 0) {
			spin_unlock_irqrestore(&trig_lock, flags);
			goto out;
		}
	}
	spin_unlock_irqrestore(&trig_lock, flags);

	entry = kzalloc(sizeof(*entry), GFP_KERNEL);
	if (!entry) {
		ret = -ENOMEM;
		goto out;
	}

	strscpy(entry->disk_name, name, DISK_NAME_LEN);
	snprintf(entry->trig_name, sizeof(entry->trig_name), "blkdev-%s", name);
	entry->trig.name = entry->trig_name;

	ret = led_trigger_register(&entry->trig);
	if (ret == 0) {
		spin_lock_irqsave(&trig_lock, flags);
		list_add_tail_rcu(&entry->list, &trig_list);
		spin_unlock_irqrestore(&trig_lock, flags);
		pr_info("ledtrig-blkdev: registered trigger %s\n", entry->trig_name);
	} else {
		kfree(entry);
	}

out:
	mutex_unlock(&reg_mutex);
	return ret;
}

static int del_disk_trigger(const char *name)
{
	struct blkdev_trig_entry *entry, *tmp, *to_remove = NULL;
	unsigned long flags;

	mutex_lock(&reg_mutex);

	spin_lock_irqsave(&trig_lock, flags);
	list_for_each_entry_safe(entry, tmp, &trig_list, list) {
		if (strcmp(entry->disk_name, name) == 0) {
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

	mutex_unlock(&reg_mutex);
	return 0;
}

/* Tracepoint callback for block_rq_complete(struct request *rq, blk_status_t error, unsigned int nr_bytes) */
static void probe_block_rq_complete(void *ignore, struct request *rq,
				    blk_status_t error, unsigned int nr_bytes)
{
	struct gendisk *disk;
	struct blkdev_trig_entry *entry;

	if (!rq || !rq->q || !rq->q->disk)
		return;

	disk = rq->q->disk;

	rcu_read_lock();
	list_for_each_entry_rcu(entry, &trig_list, list) {
		if (strcmp(entry->disk_name, disk->disk_name) == 0) {
			led_trigger_blink_oneshot(&entry->trig, BLINK_DELAY_MS, BLINK_DELAY_MS, 0);
			break;
		}
	}
	rcu_read_unlock();
}

static void lookup_tracepoint(struct tracepoint *tp, void *priv)
{
	if (strcmp(tp->name, "block_rq_complete") == 0)
		tp_rq_complete = tp;
}

/* Sysfs interface: /sys/kernel/ledtrig_blkdev/{add,remove} */
static ssize_t add_store(struct kobject *kobj, struct kobj_attribute *attr,
			 const char *buf, size_t count)
{
	char name[DISK_NAME_LEN];
	strscpy(name, buf, sizeof(name));
	strim(name);
	add_disk_trigger(name);
	return count;
}

static ssize_t remove_store(struct kobject *kobj, struct kobj_attribute *attr,
			    const char *buf, size_t count)
{
	char name[DISK_NAME_LEN];
	strscpy(name, buf, sizeof(name));
	strim(name);
	del_disk_trigger(name);
	return count;
}

static struct kobj_attribute add_attr = __ATTR_WO(add);
static struct kobj_attribute remove_attr = __ATTR_WO(remove);

static struct attribute *blkdev_attrs[] = {
	&add_attr.attr,
	&remove_attr.attr,
	NULL,
};
ATTRIBUTE_GROUPS(blkdev);

/* Scan /sys/class/block at startup */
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
		add_disk_trigger(disk_name);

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

	for_each_kernel_tracepoint(lookup_tracepoint, NULL);
	if (!tp_rq_complete) {
		pr_err("ledtrig-blkdev: tracepoint block_rq_complete not found\n");
		return -ENOENT;
	}

	blkdev_kobj = kobject_create_and_add("ledtrig_blkdev", kernel_kobj);
	if (!blkdev_kobj)
		return -ENOMEM;

	ret = sysfs_create_groups(blkdev_kobj, blkdev_groups);
	if (ret) {
		kobject_put(blkdev_kobj);
		return ret;
	}

	ret = tracepoint_probe_register(tp_rq_complete, probe_block_rq_complete, NULL);
	if (ret) {
		pr_err("ledtrig-blkdev: failed to register tracepoint: %d\n", ret);
		sysfs_remove_groups(blkdev_kobj, blkdev_groups);
		kobject_put(blkdev_kobj);
		return ret;
	}

	scan_existing_disks();
	pr_info("ledtrig-blkdev: loaded using block_rq_complete tracepoint\n");
	return 0;
}

static void __exit ledtrig_blkdev_exit(void)
{
	struct blkdev_trig_entry *entry, *tmp;
	unsigned long flags;

	tracepoint_probe_unregister(tp_rq_complete, probe_block_rq_complete, NULL);
	tracepoint_synchronize_unregister();

	sysfs_remove_groups(blkdev_kobj, blkdev_groups);
	kobject_put(blkdev_kobj);

	mutex_lock(&reg_mutex);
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
	mutex_unlock(&reg_mutex);

	pr_info("ledtrig-blkdev: unloaded\n");
}

module_init(ledtrig_blkdev_init);
module_exit(ledtrig_blkdev_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("OpenWrt Custom");
MODULE_DESCRIPTION("Dynamic per-block-device LED trigger using block tracepoints");
