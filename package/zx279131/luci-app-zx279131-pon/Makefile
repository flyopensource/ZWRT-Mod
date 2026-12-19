# SPDX-License-Identifier: GPL-2.0-only
include $(TOPDIR)/rules.mk

LUCI_TITLE:=LuCI Support for ZTE ZX279131 PON
LUCI_DEPENDS:=@TARGET_zx279131 +luci-base +zx279131-pon-tools
LUCI_PKGARCH:=all

PKG_NAME:=luci-app-zx279131-pon
PKG_VERSION:=2.0.0
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-only

include $(TOPDIR)/feeds/luci/luci.mk

# call BuildPackage - OpenWrt buildroot signature
