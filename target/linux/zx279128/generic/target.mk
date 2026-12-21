# SPDX-License-Identifier: GPL-2.0-only

ARCH:=arm
SUBTARGET:=generic
BOARDNAME:=Generic ZX279128 boards
CPU_TYPE:=cortex-a9
CPU_SUBTYPE:=neon-vfpv3
KERNELNAME:=zImage

DEFAULT_PACKAGES += \
	kmod-leds-gpio \
	kmod-gpio-button-hotplug

define Target/Description
	Build images for the ZTE / Sanechips ZX279128 SoC family
	(ARMv7 dual Cortex-A9 gateways with on-SoC PPE engine and GE PHYs).
endef
