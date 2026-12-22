# SPDX-License-Identifier: GPL-2.0-only
include $(TOPDIR)/rules.mk

PKG_NAME:=luci-app-lanpolicy
PKG_VERSION:=1.0.0
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-only

LUCI_TITLE:=LAN device routing and access policies
LUCI_DEPENDS:=+luci-base +firewall4 +ip-full +curl +dnsmasq-full
LUCI_PKGARCH:=all

define Package/luci-app-lanpolicy/conffiles
/etc/config/lanpolicy
endef

include $(TOPDIR)/feeds/luci/luci.mk

# call BuildPackage - OpenWrt buildroot signature
