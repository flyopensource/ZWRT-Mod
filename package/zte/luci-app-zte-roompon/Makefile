# SPDX-License-Identifier: GPL-2.0-only
include $(TOPDIR)/rules.mk

LUCI_TITLE:=LuCI page for stock ZTE FTTR slaves (RoomPON)
LUCI_DEPENDS:=+luci-base +zte-roompon
LUCI_PKGARCH:=all

PKG_NAME:=luci-app-zte-roompon
PKG_VERSION:=1.0.0
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-only

include $(TOPDIR)/feeds/luci/luci.mk

# call BuildPackage - OpenWrt buildroot signature
