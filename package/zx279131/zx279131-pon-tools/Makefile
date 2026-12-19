# SPDX-License-Identifier: GPL-2.0-only
include $(TOPDIR)/rules.mk

PKG_NAME:=zx279131-pon-tools
PKG_VERSION:=1.0.0
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-only

include $(INCLUDE_DIR)/package.mk

define Package/zx279131-pon-tools
  SECTION:=net
  CATEGORY:=Network
  SUBMENU:=ZTE ZX279131
  TITLE:=ZTE ZX279131 PON service and CLI management tools
  DEPENDS:=@TARGET_zx279131 +kmod-zx279131-pon
  PKGARCH:=all
endef

define Package/zx279131-pon-tools/description
  SoC-level init service, UCI configuration, and CLI/diagnostic backend
  (/usr/sbin/zx279131-pon-mgr) for ZTE ZX279131 standalone XPON boards.
endef

define Package/zx279131-pon-tools/conffiles
/etc/config/pon
endef

define Build/Compile
endef

define Package/zx279131-pon-tools/install
	$(INSTALL_DIR) $(1)/etc/config $(1)/etc/init.d $(1)/etc/uci-defaults $(1)/usr/sbin
	$(INSTALL_CONF) ./files/etc/config/pon $(1)/etc/config/pon
	$(INSTALL_BIN) ./files/etc/init.d/zx279131-pon $(1)/etc/init.d/zx279131-pon
	$(INSTALL_BIN) ./files/etc/uci-defaults/97-zx279131-pon-enable $(1)/etc/uci-defaults/97-zx279131-pon-enable
	$(INSTALL_BIN) ./files/usr/sbin/zx279131-pon-mgr $(1)/usr/sbin/zx279131-pon-mgr
endef

$(eval $(call BuildPackage,zx279131-pon-tools))
