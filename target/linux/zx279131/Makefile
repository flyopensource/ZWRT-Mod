# SPDX-License-Identifier: GPL-2.0-only

include $(TOPDIR)/rules.mk

BOARD:=zx279131
BOARDNAME:=ZTE ZX279131
SUBTARGETS:=generic
FEATURES:=dt gpio ramdisk cpiogz squashfs nand pcie usb
KERNEL_PATCHVER:=7.3

DEVICE_TYPE:=basic

define Target/Description
	Build images for ZTE ZX279131 SoC based GPON/XG-PON ONUs (standalone direct-PP/SW architecture, no NPU).
endef

include $(INCLUDE_DIR)/target.mk

ifneq ($(DUMP),1)
  ifneq ($(call qstrip,$(CONFIG_EXTERNAL_KERNEL_TREE))$(call qstrip,$(CONFIG_KERNEL_GIT_CLONE_URI)),)
    $(error The zx279131 target uses its Linux 7.3 patch series. Clear CONFIG_EXTERNAL_KERNEL_TREE and CONFIG_KERNEL_GIT_CLONE_URI)
  endif
endif

$(eval $(call BuildTarget))
