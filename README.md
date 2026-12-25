# UGREEN OpenWrt packages

An OpenWrt package feed for UGREEN NAS hardware. It includes front-panel LED
drivers, a disk activity and SMART LED monitor, a LuCI interface, and a
patched hardware monitoring driver. Build kernel modules against the same
OpenWrt target and kernel as the device.

## Packages

| Package | Purpose |
| --- | --- |
| `kmod-led-ugreen` | UGREEN front-panel LED controller driver. Depends on `kmod-i2c-i801` and `kmod-leds-gpio`. |
| `kmod-ledtrig-blkdev` | Registers `blkdev-<disk>` LED triggers for whole disks and blinks them on I/O completion. Includes a block hotplug script. |
| `hdd-led-monitor` | C++ daemon that polls `/proc/diskstats`, writes RGB values to a sysfs color node, and checks SMART health with `smartctl`. |
| `luci-app-hdd-led-monitor` | LuCI configuration page. Depends on `luci-base` and `hdd-led-monitor`. |
| `kmod-hwmon-it87-patched` | Patched ITE IT87xx hardware monitoring driver with IT8613E support. Restricted to x86_64. |

LED support depends on the NAS model and the sysfs interfaces exposed by its
drivers.

## Add the feed

From the root of an OpenWrt source checkout, add this line to
`feeds.conf.default` (or `feeds.conf` if you use one).

```text
src-git ugreen_kmods https://github.com/xptsp/openwrt-ugreen-kmods.git
```

Update and install the package definitions.

```sh
./scripts/feeds update ugreen_kmods
./scripts/feeds install -a -p ugreen_kmods
make menuconfig
```

Select the desired kernel modules under **Kernel modules**, the monitor under
**Utilities**, and the interface under **LuCI → Applications**. Build the
firmware or packages using your usual OpenWrt build process.

## HDD LED monitor

The package installs `/etc/config/hdd_led`, `/etc/init.d/hdd_led`, and
`/usr/bin/hdd_led_monitor`. The sample configuration contains two enabled
`hdd_led` sections. Set each section to match the disk and writable LED color
node on your device.

```uci
config hdd_led 'bay1'
    option enabled '1'
    option device 'sda'
    option led_file '/sys/class/leds/ugreen_disk1/color'
    option interval '100'
    option idle_color '#000028'
    option act_color '#00FF00'
    option fault_color '#FF0000'
    option smart_interval '600'
```

- `device` is the block device name as shown in `/proc/diskstats`, without
  the `/dev/` prefix.
- `led_file` is the writable sysfs color node. The daemon writes three
  space-separated decimal RGB values and sets a sibling `trigger` node to
  `none` if it can open it.
- `interval` is the polling interval in milliseconds.
- `idle_color`, `act_color`, and `fault_color` use six hexadecimal digits,
  optionally prefixed with `#` or `0x`. Use six digits even if the LuCI
  form accepts a three-digit value.
- `smart_interval` is the SMART check interval in seconds. The daemon checks
  at startup and uses the fault color when `smartctl -H` reports failure bits
  3 or 4. Activity flashes return to the current idle or fault color.

The service starts one process per enabled `hdd_led` section with both
`device` and `led_file` set. The package depends on `smartmontools` and
`libstdcpp`. After editing the configuration, restart the service.

```sh
/etc/init.d/hdd_led restart
```

The LuCI page appears under **Services → HDD LED Monitor**. The current LuCI
view edits sections of type `drive`, while the service reads `hdd_led`
sections. Until these types match, edit `/etc/config/hdd_led` directly for
settings the service will use.

## Block-device LED triggers

`kmod-ledtrig-blkdev` scans `/sys/class/block` at load time and uses kernel
probes to track disk additions, removals, and I/O completions. It creates
triggers such as `blkdev-sda` and `blkdev-nvme0n1` for supported whole-disk
names. The module requires kprobes and the kernel symbols
`blk_account_io_done`, `device_add_disk`, and `del_gendisk`.

For an LED exposing a writable `trigger` attribute, select an available
trigger with the following command, replacing the LED and disk names.

```sh
led=your-led-name
cat "/sys/class/leds/$led/trigger"
echo blkdev-sda > "/sys/class/leds/$led/trigger"
```

The installed `/etc/hotplug.d/block/99-led-trigger` script restarts the
OpenWrt LED service after a one-second delay on matching disk add/remove
events for the disk names matched by the script (common `sd` and `nvme`
names). The monitor daemon clears the LED trigger when it starts, so use
separate LEDs if you want both trigger-driven activity and monitor colors.

## License

The monitor declares `GPL-2.0-or-later`, the LuCI package declares
`Apache-2.0`, and the block-device trigger source declares `GPL-2.0`.
The external kernel drivers carry their own upstream licensing terms:

- [UGREEN LED controller driver](https://github.com/miskcoo/ugreen_leds_controller)
- [Patched IT87 driver](https://github.com/shauno8/it87)
