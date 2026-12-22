# SPDX-License-Identifier: GPL-2.0-only
include $(TOPDIR)/rules.mk

PKG_NAME:=luci-app-ipv6guard
PKG_VERSION:=1.0.0
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-only

LUCI_TITLE:=LAN IPv6 device allowlist
LUCI_DEPENDS:=@IPV6 +luci-base +firewall4 +odhcpd-ipv6only
LUCI_PKGARCH:=all

define Package/luci-app-ipv6guard/conffiles
/etc/config/ipv6guard
endef

include $(TOPDIR)/feeds/luci/luci.mk

# call BuildPackage - OpenWrt buildroot signature
