# SPDX-License-Identifier: GPL-2.0-only
#
# Installer and restore tools for the ZTE G100P/G100S-17N3 (512 MiB NAND) RAM
# transit image (Device/zte_g100s-17n3-migrate only, never in the normal
# firmware). zwrt-nandblk is linked statically so the very same binary also
# runs on the stock ZTE firmware (32-bit armhf userland, aarch64 kernel).
include $(TOPDIR)/rules.mk

PKG_NAME:=zte-g100-migrate
PKG_RELEASE:=1
PKG_FILE_DEPENDS:=$(CURDIR)/files $(CURDIR)/src
PKG_LICENSE:=GPL-2.0-only
# static, non-PIE: no program interpreter, runs on the stock userland
PKG_ASLR_PIE:=0

include $(INCLUDE_DIR)/package.mk

define Package/zte-g100-migrate
  SECTION:=utils
  CATEGORY:=Utilities
  TITLE:=ZTE G100P/G100S-17N3 stock <-> ZWRT transit installer (zttl)
  DEPENDS:=@TARGET_zte_zx279133 +ubi-utils +nand-utils +uboot-envtools
endef

define Package/zte-g100-migrate/description
  Tools for the RAM-only transit initramfs of the ZTE G100P/G100S-17N3
  (512 MiB SPI-NAND): zwrt-nandblk (static strict NAND helper, also used on
  the stock firmware), zwrt-g100-install (transit -> ZWRT on flash) and
  zwrt-g100-restore (write a full physical stock backup back).
endef

define Build/Prepare
	mkdir -p $(PKG_BUILD_DIR)
	$(CP) ./src/* $(PKG_BUILD_DIR)/
endef

define Build/Compile
	$(MAKE) -C $(PKG_BUILD_DIR) \
		CC="$(TARGET_CC)" \
		CFLAGS="$(TARGET_CFLAGS)" \
		CPPFLAGS="$(TARGET_CPPFLAGS)" \
		LDFLAGS="$(TARGET_LDFLAGS) -static"
endef

define Package/zte-g100-migrate/install
	$(INSTALL_DIR) $(1)/usr/sbin $(1)/usr/lib/zwrt-g100 $(1)/etc/profile.d
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/zwrt-nandblk $(1)/usr/sbin/zwrt-nandblk
	$(INSTALL_BIN) ./files/zwrt-g100-install $(1)/usr/sbin/zwrt-g100-install
	$(INSTALL_BIN) ./files/zwrt-g100-restore $(1)/usr/sbin/zwrt-g100-restore
	$(INSTALL_DATA) ./files/zwrt-g100-lib.sh $(1)/usr/lib/zwrt-g100/lib.sh
	$(INSTALL_DATA) ./files/zwrt-transit.profile $(1)/etc/profile.d/zwrt-transit.sh
endef

$(eval $(call BuildPackage,zte-g100-migrate))
