# SPDX-License-Identifier: GPL-2.0-only

include $(TOPDIR)/rules.mk
include $(INCLUDE_DIR)/image.mk

# Linux 7.3 bundled dtc removed the obsolete graph_child_address check.
DTC_FLAGS := $(filter-out -Wno-graph_child_address,$(DTC_FLAGS))

KERNEL_LOADADDR := 0x80200000
KERNEL_ENTRY := 0x80200000

# T60G stock U-Boot (2016.01-rc3) unconditionally reads FIT load/entry as
# 64-bit (2-cell) values regardless of #address-cells; emit 64-bit cells.
define Build/fit-64bit
	$(call Build/fit-its,$(1))
	$(SED) 's/#address-cells = <1>;/#address-cells = <2>;/' \
	       -e 's/load = <\([^>]*\)>;/load = <0x0 \1>;/' \
	       -e 's/entry = <\([^>]*\)>;/entry = <0x0 \1>;/' $@.its
	$(call Build/fit-image,$(1))
endef

define Device/Default
  PROFILES := Default
  FILESYSTEMS := squashfs
  KERNEL_NAME := Image
  KERNEL = kernel-bin | gzip | fit-64bit gzip $$(KDIR)/image-$$(firstword $$(DEVICE_DTS)).dtb
  KERNEL_INITRAMFS = kernel-bin | gzip | fit-64bit gzip $$(KDIR)/image-$$(firstword $$(DEVICE_DTS)).dtb with-initrd
  KERNEL_SUFFIX := .itb
  KERNEL_INITRAMFS_SUFFIX := .itb
  DEVICE_DTS_DIR := $(DTS_DIR)/zte
  DEVICE_DTS_CONFIG := config-1
  IMAGES :=
endef

include zx279131-onu.mk
-include $(sort $(wildcard $(CURDIR)/boards/*.mk))

$(eval $(call BuildImage))
