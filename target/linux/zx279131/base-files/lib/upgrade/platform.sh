# SPDX-License-Identifier: GPL-2.0-only
#
# ZX279131 sysupgrade platform hooks.
# Boards with validated NAND layouts can opt into nand_do_upgrade() here.

PART_NAME=firmware
REQUIRE_IMAGE_METADATA=1

platform_check_image() {
	local board="$(board_name)"

	case "$board" in
	ruijie,t60g)
		echo "sysupgrade is not enabled yet for $board (initramfs bring-up profile)" >&2
		return 1
		;;
	*)
		echo "Unsupported ZX279131 board for sysupgrade: $board" >&2
		return 1
		;;
	esac
}

platform_do_upgrade() {
	local board="$(board_name)"

	case "$board" in
	*)
		default_do_upgrade "$1"
		;;
	esac
}
