# SPDX-License-Identifier: GPL-2.0-only
include $(TOPDIR)/rules.mk

PKG_NAME:=zte-mcast-offload
PKG_VERSION:=1.0.0
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-only

include $(INCLUDE_DIR)/package.mk

define Package/zte-mcast-offload
  SECTION:=net
  CATEGORY:=Network
  TITLE:=ZTE NPU multicast offload defaults (IGMP/MLD snooping on PON bridges)
  DEPENDS:=@TARGET_zte_zx279133 +kmod-zte-npu
  PKGARCH:=all
endef

define Package/zte-mcast-offload/description
  Turns on IGMP/MLD snooping on every Linux bridge that holds a PON uplink
  port (pon, pon.<vid> or a VLAN on pon), so the NPU native multicast
  pipeline can replicate IPTV in hardware. Only runtime sysfs is written;
  no UCI network option is changed. Disable with zte_mcast.global.auto_snooping=0.
endef

define Package/zte-mcast-offload/conffiles
/etc/config/zte_mcast
endef

define Build/Compile
endef

define Package/zte-mcast-offload/install
	$(INSTALL_DIR) $(1)/etc/config $(1)/etc/init.d $(1)/usr/libexec \
		$(1)/etc/hotplug.d/iface $(1)/etc/hotplug.d/net
	$(INSTALL_CONF) ./files/zte_mcast.config $(1)/etc/config/zte_mcast
	$(INSTALL_BIN) ./files/zte-mcast.init $(1)/etc/init.d/zte-mcast
	$(INSTALL_BIN) ./files/zte-mcast-snoop $(1)/usr/libexec/zte-mcast-snoop
	$(INSTALL_DATA) ./files/40-zte-mcast.hotplug $(1)/etc/hotplug.d/iface/40-zte-mcast
	$(INSTALL_DATA) ./files/40-zte-mcast.hotplug $(1)/etc/hotplug.d/net/40-zte-mcast
endef

$(eval $(call BuildPackage,zte-mcast-offload))
