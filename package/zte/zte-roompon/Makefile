# SPDX-License-Identifier: GPL-2.0-only
include $(TOPDIR)/rules.mk

PKG_NAME:=zte-roompon
PKG_VERSION:=1.0.0
PKG_RELEASE:=9
PKG_FILE_DEPENDS:=$(CURDIR)/src $(CURDIR)/files
PKG_LICENSE:=GPL-2.0-only

include $(INCLUDE_DIR)/package.mk

define Package/zte-roompon
  SECTION:=net
  CATEGORY:=Network
  TITLE:=RoomPON master for stock ZTE FTTR slaves (G1615 family)
  DEPENDS:=+libubox +libubus +libblobmsg-json +libjson-c +libuci +zlib
endef

define Package/zte-roompon/description
 Master side of RoomPON, the ZTE FTTR master/slave protocol over IP
 (TCP 23003/23002), so that stock ZTE FTTR slaves such as the G1615
 register behind a ZWRT FTTR master and can be managed from it:
 status, clients, Wi-Fi/radio info, reboot, upgrade, WAN LED, over MF
 (mf_mqtt) or, for slaves without mf_mqtt, over ZSCP.
endef

define Package/zte-roompon/conffiles
/etc/config/zte_roompon
endef

TARGET_CFLAGS += -std=gnu11 -Wall -Wextra -Werror -Os -ffunction-sections -fdata-sections
TARGET_LDFLAGS += -Wl,--gc-sections

define Build/Prepare
	mkdir -p $(PKG_BUILD_DIR)
	$(CP) ./src/* $(PKG_BUILD_DIR)/
endef

define Build/Compile
	$(TARGET_CC) $(TARGET_CPPFLAGS) $(TARGET_CFLAGS) \
		$(PKG_BUILD_DIR)/rp_proto.c \
		$(PKG_BUILD_DIR)/roompond.c \
		$(TARGET_LDFLAGS) -lubox -lubus -lblobmsg_json -ljson-c -luci -lz \
		-o $(PKG_BUILD_DIR)/zte-roompond
endef

define Package/zte-roompon/install
	$(INSTALL_DIR) $(1)/usr/sbin $(1)/etc/config $(1)/etc/init.d $(1)/etc/uci-defaults
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/zte-roompond $(1)/usr/sbin/zte-roompond
	$(INSTALL_CONF) ./files/zte_roompon.config $(1)/etc/config/zte_roompon
	$(INSTALL_BIN) ./files/zte-roompon.init $(1)/etc/init.d/zte-roompon
	$(INSTALL_BIN) ./files/95_zte-roompon-migrate $(1)/etc/uci-defaults/95_zte-roompon-migrate
endef

$(eval $(call BuildPackage,zte-roompon))
