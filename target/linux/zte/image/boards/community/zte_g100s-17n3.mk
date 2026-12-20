# SPDX-License-Identifier: GPL-2.0-only
#
# ZTE ZXEN G100S-17N3 / G100P-17N3 with 512 MiB SPI-NAND (FTTR Wi-Fi 7 gateway):
#  - ZX279133 (133s, dual Cortex-A53, capped at 1.2 GHz), 512 MiB DDR3,
#    512 MiB SPI-NAND (256 KiB PEB): 16 MiB raw FIT kernel @ 0x01c00000 +
#    464 MiB shared dynamic UBI @ 0x02c00000; u-boot/others/parameter tags/
#    wlan/usercfg/dbus and the single U-Boot env @ 0x300000 stay read-only.
#  - Boot: U-Boot runs bootcmd=run zwrt_load_k zwrt_boot (nand read
#    0x88000000 0x1c00000 0xf00000; bootm 0x88000000#config-1), written once
#    at migration (zttl transit or TTL), never by this firmware. There is a
#    single system and no automatic rollback: a broken upgrade needs TTL.
#  - 1x 2.5G RTL8226B behind the ZX279201 companion (lan1) + 4x 1G
#    (lan2..lan5), XG-PON GN28L95 upstream BoB on SoC I2C0.
#  - FTTR master: ZX279201 GPON mini-OLT + UX3326S BoB (zte-fttrd).
#  - MediaTek MT7993 Wi-Fi 7 (mt7996e), caldata from JFFS2 "wlan" built by
#    zte-wlan-caldata into the DT "mediatek,eeprom-file".
#
# The device name, DT compatible, compat version 2.0, SUPPORTED_DEVICES and
# the flash layout match the Heroicus ZWRT-G100S-17N3 464 MiB builds, so the
# two firmwares can sysupgrade to each other (use -n across them).
# U-Boot reads 0xf00000 bytes of the kernel partition: KERNEL_SIZE 15360k
# leaves 1 MiB (4 PEBs) for bad blocks.

define Device/zte_g100s-17n3
  $(Device/zte-xgpon-onu-nand-ubi)
  DEVICE_VENDOR := ZTE
  DEVICE_MODEL := ZXEN G100S/G100P-17N3
  DEVICE_VARIANT := 512M NAND
  DEVICE_DTS := zx279133-zte-g100s-17n3
  DEVICE_COMPAT_VERSION := 2.0
  DEVICE_COMPAT_MESSAGE := 464 MiB single-system UBI layout (16 MiB kernel @ 0x1c00000 + 464 MiB ubi @ 0x2c00000)
  KERNEL_SIZE := 15360k
  DEVICE_PACKAGES += \
	kmod-zte-zx279201 \
	kmod-mt7996e \
	kmod-mt7990-firmware \
	wpad-openssl \
	iw \
	iwinfo \
	uboot-envtools \
	zte-wlan-caldata \
	zte-fttrd \
	zte-roompon \
	luci-app-zte-fttr \
	luci-app-zte-roompon \
	zmesh-agent \
	zmeshd \
	zmesh-ctl \
	luci-app-zmesh
  SUPPORTED_DEVICES := zte,g100s-17n3 zte,zxen-g100s-17n3
endef
TARGET_DEVICES += zte_g100s-17n3

# RAM transit / recovery initramfs (no flash image). Same board and layout,
# but the migrate DTS drops the "linux,ubi" compatible so a stock or damaged
# ubi area is never attached automatically, and disables WOE (no 64 MiB WOE
# DDR reservation). Small package set: no PON, laser, Wi-Fi, LuCI, multicast
# (zte-mcast-offload comes with ZTE_ONU_COMMON_PACKAGES, which the := below
# replaces) or tunnel/crypto packages. The CI gate checks it as role
# "transit". Needs CONFIG_TARGET_ROOTFS_INITRAMFS (separate xz initrd FIT,
# see image/Config.in).
#  - HARD LIMIT: the initramfs .itb must be <= 0xf00000 bytes. U-Boot loads it
#    with "nand read 0x88000000 <slot> 0xf00000" (zttl stage-1 env and the
#    final env alike); the build scripts fail above that.
#  - zte-g100-migrate carries the installer (zwrt-g100-install), the stock
#    restore (zwrt-g100-restore) and the static helper zwrt-nandblk that the
#    stock firmware runs too. The PLATFORM_COMMON selects named below are
#    switched off for this profile in image/Config.in (kmod-zte-fnoffload
#    still comes in as a dependency of zte-core); -luci etc. drop
#    DEFAULT_PACKAGES.tweak.
#  - No kmod-zte-zx279201: only the 1G ports lan2..lan5 work in the transit.
define Device/zte_g100s-17n3-migrate
  $(Device/zte-xgpon-onu-nand-ubi)
  DEVICE_VENDOR := ZTE
  DEVICE_MODEL := ZXEN G100S/G100P-17N3
  DEVICE_VARIANT := 512M NAND RAM transit
  DEVICE_DTS := zx279133-zte-g100s-17n3-migrate
  DEVICE_COMPAT_VERSION := 2.0
  KERNEL_SIZE := 15360k
  DEVICE_PACKAGES := \
	kmod-zte-npu kmod-zte-direct-ge \
	dropbear openssh-sftp-server dnsmasq \
	mtd ubi-utils nand-utils uboot-envtools zte-g100-migrate \
	-luci -default-settings-chn -block-mount -kmod-nf-nathelper \
	-kmod-npu-tun -kmod-zte-fnoffload -kmod-nf-flow -kmod-nft-offload -kmod-nf-nat6 \
	-kmod-ip6-tunnel -kmod-sit -kmod-ipip -kmod-gre -kmod-gre6 -kmod-wireguard -kmod-vxlan \
	-ds-lite -6in4 -6rd -gre -wireguard-tools -luci-proto-ipv6 -luci-proto-wireguard -luci-proto-gre \
	-ethtool -kmod-ipsec -kmod-ipsec4 -kmod-ipsec6 -kmod-xfrm-interface -kmod-nft-xfrm -xfrm -luci-proto-xfrm \
	-kmod-tls -kmod-dm -kmod-crypto-essiv -kmod-macsec \
	-kmod-crypto-aead -kmod-crypto-authenc -kmod-crypto-cbc -kmod-crypto-ccm -kmod-crypto-cmac \
	-kmod-crypto-ctr -kmod-crypto-des -kmod-crypto-ecb -kmod-crypto-echainiv -kmod-crypto-gcm \
	-kmod-crypto-hmac -kmod-crypto-md5 -kmod-crypto-seqiv -kmod-crypto-sha1 -kmod-crypto-sha256 \
	-kmod-crypto-sha512 -kmod-crypto-user -zx-sec-ctl \
	-libopenssl-conf -libopenssl-devcrypto -openssl-util \
	-luci-app-cpufreq -luci-i18n-cpufreq-zh-cn
  IMAGES :=
  SUPPORTED_DEVICES := zte,g100s-17n3 zte,zxen-g100s-17n3
endef
TARGET_DEVICES += zte_g100s-17n3-migrate
