# SPDX-License-Identifier: GPL-2.0-only
#
# Standalone ZTE ZX279131 XPON kernel module (direct-PP/SW SoC, no NPU).

define KernelPackage/zx279131-pon
  SUBMENU:=Network Devices
  TITLE:=ZTE ZX279131 standalone XPON driver
  DEPENDS:=@TARGET_zx279131
  KCONFIG:=CONFIG_ZTE_ZX279131_PON=m
  FILES:=$(LINUX_DIR)/drivers/net/ethernet/zte/zx279131-pon.ko
endef

define KernelPackage/zx279131-pon/description
 Standalone XPON driver for the ZTE ZX279131 built-in PON block:
 top_crm PLL bring-up, SerDes table, XMAC XG-PON init and PLOAM state
 machine (O1 -> O3 -> O4 -> O5, SN/REG_ID, EqD, Assign_Alloc-ID).
endef

$(eval $(call KernelPackage,zx279131-pon))
