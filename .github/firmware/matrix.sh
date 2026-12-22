#!/usr/bin/env bash
# matrix.sh <source tree> [selection]
#
# Lists the firmware packages of a ZWRT-Mod source tree, one line each:
#   id  kind  profile  repo  image
#     kind   own      built with a device repository's recipe (packages.tsv)
#            default  every other device: repository default configuration
#     repo   device repository, "-" for default packages
#     image  flash    has a sysupgrade image
#            ram      initramfs only: the device recipe sets an empty IMAGES
#            blob     initramfs only, unless vendor files that are not in the tree are given
#
# The devices are read from TARGET_DEVICES in target/linux/zte/image, so a new board
# needs no change here. Selection: words split by blanks or commas, each one of
#   all | own | default | <id> | <profile> | g7615av5, g100p, f7005mv3 | a shell pattern
set -euo pipefail
export LC_ALL=C
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
src=$1 selection=${2:-all}
image_dir=$src/target/linux/zte/image
[ -d "$image_dir" ] || { echo "matrix.sh: no $image_dir" >&2; exit 2; }

mapfile -t files < <(find "$image_dir" -type f \( -name '*.mk' -o -name Makefile \) | sort)
packages=$(awk '
	{ sub(/\r$/, "") }
	FILENAME == table { if (NF >= 6 && $1 !~ /^#/) { ids[++n] = $1; prof[n] = $2; repo[n] = $3 } next }
	/^define Device\// { name = substr($2, 8); next }
	/^endef/ { name = ""; next }
	name != "" && /^[ \t]*IMAGES[ \t]*:=/ {
		value = $0; sub(/^[^=]*=[ \t]*/, "", value)
		image[name] = value == "" ? "ram" : value ~ /^\$\(if/ ? "blob" : "flash"
	}
	/^[ \t]*TARGET_DEVICES[ \t]*\+=/ { sub(/^[^=]*=/, ""); for (i = 1; i <= NF; i++) if (!($i in device)) { device[$i]; order[++m] = $i } }
	END {
		for (i = 1; i <= n; i++) {
			own[prof[i]]
			if (!(prof[i] in device)) { print "not in this source: " ids[i] > "/dev/stderr"; continue }
			print ids[i], "own", prof[i], repo[i], (ids[i] ~ /-transit$/ ? "ram" : prof[i] in image ? image[prof[i]] : "flash")
		}
		for (i = 1; i <= m; i++) if (!(order[i] in own))
			print order[i], "default", order[i], "-", (order[i] in image ? image[order[i]] : "flash")
	}' table="$here/packages.tsv" "$here/packages.tsv" "${files[@]}")
[ -n "$packages" ] || { echo "matrix.sh: no devices found in $image_dir" >&2; exit 2; }

set -f
read -r -a words <<<"$(tr ',\n' '  ' <<<"$selection")"
[ "${#words[@]}" -gt 0 ] || words=(all)
declare -A used=()
while read -r id kind profile repo image; do
	hit=
	for w in "${words[@]}"; do
		# shellcheck disable=SC2053,SC2254 # the words may be patterns
		case $w in
		all | "$kind") ;;
		*) if [[ $id != $w && $profile != $w ]] && ! [[ $kind = own && $id = "$w"-* ]]; then continue; fi ;;
		esac
		hit=1 used[$w]=1
	done
	[ -z "$hit" ] || printf '%s\t%s\t%s\t%s\t%s\n' "$id" "$kind" "$profile" "$repo" "$image"
done <<<"$packages"
for w in "${words[@]}"; do
	[ -n "${used[$w]:-}" ] || { echo "matrix.sh: nothing matches '$w'" >&2; exit 2; }
done
