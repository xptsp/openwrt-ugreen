include $(TOPDIR)/rules.mk
include $(INCLUDE_DIR)/kernel.mk

PKG_NAME:=ledtrig-blkdev
PKG_RELEASE:=2

include $(INCLUDE_DIR)/package.mk

define KernelPackage/ledtrig-blkdev
  SUBMENU:=LED modules
  TITLE:=Dynamic per-block-device LED trigger
  FILES:=$(PKG_BUILD_DIR)/ledtrig-blkdev.ko
  AUTOLOAD:=$(call AutoLoad,50,ledtrig-blkdev)
  KCONFIG:=CONFIG_KPROBES=y CONFIG_LEDS_TRIGGERS=y
endef

define KernelPackage/ledtrig-blkdev/description
  Dynamically registers and unregisters blkdev-<name> LED triggers
  as block devices are hotplugged or removed.
endef

define KernelPackage/ledtrig-blkdev/conffiles
/etc/hotplug.d/block/99-led-trigger
endef

define Build/Prepare
	mkdir -p $(PKG_BUILD_DIR)
	$(CP) ./src/* $(PKG_BUILD_DIR)/
endef

define Build/Compile
	$(KERNEL_MAKE) M="$(PKG_BUILD_DIR)" modules
endef

define KernelPackage/ledtrig-blkdev/install
	$(INSTALL_DIR) $(1)/etc/hotplug.d/block
	$(INSTALL_BIN) ./files/99-led-trigger.hotplug $(1)/etc/hotplug.d/block/99-led-trigger
endef

$(eval $(call KernelPackage,ledtrig-blkdev))
