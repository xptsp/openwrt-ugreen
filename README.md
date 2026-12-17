# UGREEN OpenWrt packages

This repository is an OpenWrt package feed with kernel modules and software for UGREEN NAS 
hardware. It is intended to be added to an OpenWrt source tree and built for the same target 
and kernel as the device.

## Packages

| Package | Purpose |
| --- | --- |
| `kmod-led-ugreen` | Kernel module for UGREEN NAS front panel LEDs. Depends on the I²C SMBus controller and GPIO LED support. |
| `hdd-led-monitor` | C++ daemon that watches `/proc/diskstats`, flashes a configured sysfs LED node during drive activity, and periodically checks SMART health with `smartctl`. |
| `luci-app-hdd-led-monitor` | LuCI configuration interface for the HDD LED monitor. Installs `hdd-led-monitor` as a dependency. |
| `kmod-hwmon-it87-patched` | Patched ITE IT87xx hardware monitoring kernel module, including IT8613E support. Restricted to x86_64 targets. |

The LED packages are aimed at compatible UGREEN NAS systems. Hardware support depends on the 
NAS model, its controller, and the sysfs LED nodes exposed by its kernel drivers.

## Add the feed

From the root of an OpenWrt source checkout, add this feed to `feeds.conf.default`:

```text
src-git ugreen_kmods https://github.com/xptsp/openwrt-ugreen-kmods.git
```

Then update and install its package definitions:

```sh
./scripts/feeds update ugreen_kmods
./scripts/feeds install -a -p ugreen_kmods
```

Select the desired packages with `make menuconfig` and build the firmware or packages as usual.
The packages appear under the Kernel Modules and Utilities/LuCI sections in the configuration menu.

## HDD LED monitor configuration

Installing `hdd-led-monitor` creates `/etc/config/hdd_led` and registers the `/etc/init.d/hdd_led` 
service. The sample configuration contains two drive instances. Edit each instance's options to 
match the installed disks and LED sysfs paths:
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

`device` must match a block device name in `/proc/diskstats`. `led_file` must be a writable sysfs 
LED color node supported by the hardware driver. Colors are six-digit RGB hex values, with an optional 
`#` or `0x` prefix. `interval` is the activity polling interval in milliseconds; `smart_interval` is 
the SMART check interval in seconds. The defaults set the idle color to deep blue, activity to green, 
and a SMART fault state to red.

The service starts one monitor process for each enabled configuration section that has both a device 
and an LED path. `smartmontools` is installed as a package dependency. After changing the configuration, 
restart the service:
```sh
/etc/init.d/hdd_led restart
```

When `luci-app-hdd-led-monitor` is installed, the configuration page is available in LuCI under 
**Services → HDD LED Monitor**.

## License

The HDD LED monitor package declares `GPL-2.0-or-later`; the LuCI package declares `Apache-2.0`. The 
kernel module packages fetch code from their respective upstream repositories, which carry their own 
licensing terms. Refer to the upstream projects for those terms:

- [UGREEN LED controller driver](https://github.com/miskcoo/ugreen_leds_controller)
- [Patched IT87 driver](https://github.com/shauno8/it87)
