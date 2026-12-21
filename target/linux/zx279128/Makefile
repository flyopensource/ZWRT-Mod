# SPDX-License-Identifier: GPL-2.0-only

include $(TOPDIR)/rules.mk

BOARD:=zx279128
BOARDNAME:=ZTE ZX279128
SUBTARGETS:=generic
FEATURES:=dt gpio ramdisk cpiogz squashfs nand pci pcie
KERNEL_PATCHVER:=7.3

DEVICE_TYPE:=basic

SCAN_DEPS = image/boards/*.mk

define Target/Description
	Build images for the ZTE / Sanechips ZX279128 SoC family
	(ARMv7 dual Cortex-A9 gateways with on-SoC PPE engine and GE PHYs).
endef

include $(INCLUDE_DIR)/target.mk

ifneq ($(DUMP),1)
  ifneq ($(call qstrip,$(CONFIG_EXTERNAL_KERNEL_TREE))$(call qstrip,$(CONFIG_KERNEL_GIT_CLONE_URI)),)
    $(error The zx279128 target uses its Linux 7.3 patch series. Clear CONFIG_EXTERNAL_KERNEL_TREE and CONFIG_KERNEL_GIT_CLONE_URI)
  endif
endif

# Persistent ZX279128 kernels embed a tiny source-built boot shim initramfs so
# stock U-Boot's hardcoded root=/dev/mtdblock8 jffs2 cmdline cleanly switches
# to SquashFS ("openwrt") + UBIFS ("rootfs_data"). Scoped strictly to this
# target without touching include/kernel-defaults.mk.
ZX279128_BOOT_INITRAMFS_DIR := $(KDIR)/zx279128-boot-initramfs

define Kernel/SetNoInitramfs
	rm -rf $(ZX279128_BOOT_INITRAMFS_DIR)
	mkdir -p $(ZX279128_BOOT_INITRAMFS_DIR)/dev \
		$(ZX279128_BOOT_INITRAMFS_DIR)/proc \
		$(ZX279128_BOOT_INITRAMFS_DIR)/sys \
		$(ZX279128_BOOT_INITRAMFS_DIR)/rom \
		$(ZX279128_BOOT_INITRAMFS_DIR)/ovl \
		$(ZX279128_BOOT_INITRAMFS_DIR)/newroot
	$(TARGET_CC) $(TARGET_CFLAGS) -Os -static -Wall -Wextra -Werror \
		-o $(ZX279128_BOOT_INITRAMFS_DIR)/init \
		$(CURDIR)/initramfs/init.c
	$(TARGET_CROSS)strip $(ZX279128_BOOT_INITRAMFS_DIR)/init
	mv $(LINUX_DIR)/.config.set $(LINUX_DIR)/.config.old
	grep -v INITRAMFS $(LINUX_DIR)/.config.old > $(LINUX_DIR)/.config.set
	echo 'CONFIG_INITRAMFS_SOURCE="$(ZX279128_BOOT_INITRAMFS_DIR)"' >> $(LINUX_DIR)/.config.set
	echo 'CONFIG_INITRAMFS_ROOT_UID=0' >> $(LINUX_DIR)/.config.set
	echo 'CONFIG_INITRAMFS_ROOT_GID=0' >> $(LINUX_DIR)/.config.set
	echo 'CONFIG_INITRAMFS_COMPRESSION_GZIP=y' >> $(LINUX_DIR)/.config.set
	echo '# CONFIG_INITRAMFS_FORCE is not set' >> $(LINUX_DIR)/.config.set
	echo '# CONFIG_INITRAMFS_PRESERVE_MTIME is not set' >> $(LINUX_DIR)/.config.set
endef

$(eval $(call BuildTarget))
