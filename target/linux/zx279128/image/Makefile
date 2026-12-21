# SPDX-License-Identifier: GPL-2.0-only

include $(TOPDIR)/rules.mk
include $(INCLUDE_DIR)/image.mk

# Linux 7.3's dtc no longer implements this legacy graph check.
DTC_FLAGS := $(filter-out -Wno-graph_child_address,$(DTC_FLAGS))

define Build/zx279128-sysupgrade
	$(STAGING_DIR_HOST)/bin/python3 \
		$(CURDIR)/../mkfw/zx279128-mkfw.py \
		"$(IMAGE_KERNEL)" "$(IMAGE_ROOTFS)" "$@"
endef

define Device/Default
  PROFILES := Default
  FILESYSTEMS := squashfs
  DEVICE_DTS_DIR := $(DTS_DIR)/zte
  IMAGES :=
endef

-include $(sort $(wildcard $(CURDIR)/boards/*.mk))

$(eval $(call BuildImage))
