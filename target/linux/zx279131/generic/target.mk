# SPDX-License-Identifier: GPL-2.0-only

ARCH:=aarch64
SUBTARGET:=generic
BOARDNAME:=Generic ZX279131 boards
CPU_TYPE:=cortex-a53
KERNELNAME:=Image dtbs

DEFAULT_PACKAGES += \
	ip-full \
	ethtool \
	mdio-tools \
	i2c-tools \
	mtd \
	ubi-utils \
	nand-utils

define Target/Description
	Build images for ZTE ZX279131 based GPON/XG-PON ONUs.
endef
