# SPDX-License-Identifier: GPL-2.0-only
#
# ZTE ZXHN Z500 (China Telecom / ZTE 3-port gateway, HW V11):
#  - ZX279128S (dual ARMv7 Cortex-A9), 128 MiB DDR3, 128 MiB SPI-NAND (W25N01GV)
#  - On-die PPE engine + 3-port GE switch with integrated GE PHYs
#    (WAN @MDIO 0xa, LAN1 @0xb, LAN2 @0xd)
#  - MT7613BE (5 GHz) on PCIe0, MT7603E (2.4 GHz) on PCIe1, no physical USB.

# Stock zxboot keeps its Ethernet DMA rings at 0x41000000 / 0x41800000 while
# booting a TFTP'd uImage. Load at 0x42800040 (+64B uImage header) so bootm
# enters the payload cleanly without overlapping zxboot DMA rings.
RAMBOOT_ADDR := 0x42800040

define Build/uImage-ramboot-zx128
	$(if $(UIMAGE_TIME),SOURCE_DATE_EPOCH="$(UIMAGE_TIME)") \
	mkimage -A $(LINUX_KARCH) -O linux -T kernel -C none \
		-a $(RAMBOOT_ADDR) -e $(RAMBOOT_ADDR) \
		-n '$(call toupper,$(LINUX_KARCH)) $(VERSION_DIST) Linux-$(LINUX_VERSION)' \
		-d $@ $@.new
	mv $@.new $@
endef

define Device/zte_zxhn-z500
  DEVICE_VENDOR := ZTE
  DEVICE_MODEL := ZXHN Z500
  DEVICE_DTS := zx279128s-zte-zxhn-z500
  SUPPORTED_DEVICES := zte,zxhn-z500 zte,z500
  KERNEL_NAME := zImage
  KERNEL_LOADADDR := 0x40008000
  KERNEL_ENTRY := 0x40008000
  KERNEL = kernel-bin | append-dtb | uImage none
  KERNEL_INITRAMFS = kernel-bin | append-dtb | uImage-ramboot-zx128
  KERNEL_INITRAMFS_SUFFIX := .uImage
  IMAGE_SIZE := 8192k
  DEVICE_PACKAGES := \
	kmod-mt7603 \
	kmod-mt7615e \
	kmod-mt7615-firmware \
	wpad-basic-mbedtls \
	nand-utils \
	ubi-utils
  IMAGES := sysupgrade.bin
  IMAGE/sysupgrade.bin := zx279128-sysupgrade | append-metadata
endef
TARGET_DEVICES += zte_zxhn-z500
