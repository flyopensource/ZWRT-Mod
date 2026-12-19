# SPDX-License-Identifier: GPL-2.0-only
# zttl RAM transit (ZTE G100P/G100S-17N3): show what to run after login.
# Only when / is the initramfs; harmless anywhere else.
if [ -e /proc/device-tree/chosen/linux,initrd-start ] &&
	awk '$2 == "/" { t = $3 } END { exit !(t == "rootfs" || t == "tmpfs" || t == "ramfs") }' /proc/mounts 2>/dev/null; then
	cat <<'ZTTL_EOF'

  ZWRT RAM transit for the ZTE G100P/G100S-17N3 (512 MiB NAND) - nothing on flash is mounted.
  Only the 1G ports (lan2..lan5) work here; the 2.5G port (lan1) does not.

  Install ZWRT (PC runs "sh zttl.sh serve" at 192.168.1.100):
      zwrt-g100-install -s 192.168.1.100:8000
      zwrt-g100-install --check -s 192.168.1.100:8000      (read-only dry run)
      zwrt-g100-install --abort                            (back to stock, only before ubiformat)
  Write a full stock backup back (PC ran "sh zttl.sh restore-prep <backup dir>"; untested):
      zwrt-g100-restore -s 192.168.1.100:8000

ZTTL_EOF
fi
