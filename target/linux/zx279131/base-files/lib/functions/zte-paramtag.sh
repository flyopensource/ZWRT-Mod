#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Read a 6-byte MAC entry from ZTE parameter-tags JFFS2 "paramtag" (TAGH0201).
# Usage: zte_paramtag_read_tag <4-hex-digit-tag>   (e.g. 0001, 0180, 0401)

zte_paramtag_read_tag() {
	local want="$1"
	local mtd_idx mnt mac

	mtd_idx=$(find_mtd_index "parameter-tags")
	[ -n "$mtd_idx" ] || mtd_idx=$(find_mtd_index "parameter_tags")
	[ -n "$mtd_idx" ] || mtd_idx=$(find_mtd_index "parameter tags")
	[ -n "$mtd_idx" ] || return 1

	grep -q '[[:space:]]jffs2$' /proc/filesystems 2>/dev/null || return 1

	mnt=$(mktemp -d /tmp/ptag.XXXXXX) || return 1
	if mount -t jffs2 -o ro "/dev/mtdblock${mtd_idx}" "$mnt" 2>/dev/null; then
		if [ -f "$mnt/paramtag" ]; then
			mac=$(hexdump -v -e '1/1 "%02x"' "$mnt/paramtag" | awk -v want="$want" '
			function hbyte(s, p,   a, b) {
				a = index("0123456789abcdef", substr(s, p, 1)) - 1
				b = index("0123456789abcdef", substr(s, p + 1, 1)) - 1
				return (a >= 0 && b >= 0) ? (a * 16 + b) : -1
			}
			function hu16le(s, p,   lo, hi) {
				lo = hbyte(s, p); hi = hbyte(s, p + 2)
				return (lo >= 0 && hi >= 0) ? (lo + hi * 256) : -1
			}
			{
				s = tolower($0)
				if (substr(s, 1, 8) != "54414748") exit 1
				pos = 41
				n = length(s)
				while (pos + 11 <= n) {
					tag = substr(s, pos, 4)
					alen = hu16le(s, pos + 8)
					if (alen < 0) exit 1
					if (tag == want && alen == 6 && pos + 23 <= n) {
						printf "%s:%s:%s:%s:%s:%s",
							substr(s, pos+12, 2), substr(s, pos+14, 2),
							substr(s, pos+16, 2), substr(s, pos+18, 2),
							substr(s, pos+20, 2), substr(s, pos+22, 2)
						exit 0
					}
					step = int((6 + alen + 3) / 4) * 4
					if (step <= 0) exit 1
					pos += step * 2
				}
				exit 1
			}')
		fi
		umount "$mnt" 2>/dev/null
	fi
	rmdir "$mnt" 2>/dev/null

	mac=$(macaddr_canonicalize "$mac")
	[ -n "$mac" ] && echo "$mac"
}

zte_paramtag_read_mac() {
	zte_paramtag_read_tag 0001
}
