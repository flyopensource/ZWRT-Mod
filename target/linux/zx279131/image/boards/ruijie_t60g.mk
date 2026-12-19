# SPDX-License-Identifier: GPL-2.0-only
#
# Star-Net Ruijie T60G (ZX279131, 512 MiB DDR3, 256 MiB NAND, 4GE + XG-PON)
# Canonical ZX279131 board template: initial bring-up produces an initramfs
# FIT image for RAM boot over UART. NAND flashing remains disabled (IMAGES :=)
# until the Denali NAND driver and stock partition map are verified on hardware.

define Device/ruijie_t60g
  $(Device/zx279131-onu)
  DEVICE_VENDOR := Ruijie
  DEVICE_MODEL := T60G
  DEVICE_DTS := zx279131-ruijie-t60g
  SUPPORTED_DEVICES += ruijie,t60g
  IMAGES :=
endef
TARGET_DEVICES += ruijie_t60g
