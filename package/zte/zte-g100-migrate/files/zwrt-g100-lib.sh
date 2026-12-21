# SPDX-License-Identifier: GPL-2.0-only
#
# Shared shell functions for zwrt-g100-install and zwrt-g100-restore, which
# run in the ZWRT RAM transit system of the ZTE G100P/G100S-17N3 (512 MiB NAND).
# Sourced, not executed. Partitions are always found by name and checked
# against fixed sizes and offsets; mtd numbers are never assumed.
# Never prints U-Boot env values other than the zwrt_* / bootcmd keys.

ZT_HELPER=/usr/sbin/zwrt-nandblk
ZT_WORK=/tmp/zttl
ZT_ITB=zwrt-zte-zx279133-zte_g100s-17n3-migrate-initramfs.itb
ZT_IMG=zwrt-zte-zx279133-zte_g100s-17n3-squashfs-sysupgrade.bin
ZT_SRC=
ZT_DIR=
# --sha256: SHA-256 of the list fetched over -s (SHA256SUMS, restore.manifest)
ZT_PIN=

ZT_BOOT="bootm 0x88000000#config-1"
ZT_LOAD_KERNEL="nand read 0x88000000 0x1c00000 0xf00000"
ZT_LOAD_KERNEL2="nand read 0x88000000 0x5c00000 0xf00000"
ZT_BOOTCMD_FINAL="run zwrt_load_k zwrt_boot"
ZT_BOOTCMD_ONESHOT="run zwrt_disarm zwrt_save zwrt_load_k zwrt_boot; zxboot"
# sha256 of 0x20000 bytes of 0xFF
ZT_FF128K_SHA=b5a41c3758763bbec72769fab4a2533bf2db0b6312d93d25a695f9e4b9e02260

zt_log() { printf '[zttl] %s\n' "$*"; }
zt_warn() { printf '[zttl] WARNING: %s\n' "$*" >&2; }
# ZT_DIE_HINT: set by a script while a step runs whose failure must not be
# followed by a reboot; every zt_die (also from these lib functions) prints it.
ZT_DIE_HINT=
zt_die() {
	printf '[zttl] ERROR: %s\n' "$*" >&2
	[ -z "$ZT_DIE_HINT" ] || printf '[zttl] !!! %s\n' "$ZT_DIE_HINT" >&2
	exit "${ZT_DIE_RC:-2}"
}

# zt_confirm WORD: the user must type WORD exactly
zt_confirm() {
	local ans
	printf '[zttl] Type %s to continue, anything else aborts: ' "$1"
	read -r ans || ans=
	[ "$ans" = "$1" ] || zt_die "not confirmed; nothing more was done"
}

zt_sha() { sha256sum "$1" | cut -d' ' -f1; }
zt_size() { wc -c < "$1" | tr -d ' '; }
zt_hex() { printf '0x%x' "$1"; }

# Index of the unique MTD partition named $1, or fail.
zt_mtd() {
	local f d i found=
	for f in /sys/class/mtd/mtd*/name; do
		[ -f "$f" ] || continue
		d=${f%/name}
		i=${d##*/mtd}
		case "$i" in '' | *[!0-9]*) continue ;; esac
		[ "$(cat "$f")" = "$1" ] || continue
		[ -z "$found" ] || return 1
		found=$i
	done
	[ -n "$found" ] || return 1
	echo "$found"
}

# zt_check_part NAME SIZE OFFSET [ro|rw]; sets ZT_IDX
zt_check_part() {
	local name="$1" size="$2" ofs="$3" want="${4:-}" i s o fl
	i=$(zt_mtd "$name") || zt_die "MTD partition \"$name\" missing or not unique"
	s=$(cat "/sys/class/mtd/mtd$i/size" 2>/dev/null)
	o=$(cat "/sys/class/mtd/mtd$i/offset" 2>/dev/null)
	[ -n "$s" ] && [ "$s" -eq "$((size))" ] ||
		zt_die "mtd$i \"$name\" size ${s:-?} is not $size"
	[ -n "$o" ] && [ "$o" -eq "$((ofs))" ] ||
		zt_die "mtd$i \"$name\" offset ${o:-?} is not $ofs"
	[ "$(cat "/sys/class/mtd/mtd$i/erasesize")" -eq $((0x40000)) ] ||
		zt_die "mtd$i \"$name\" erasesize is not 0x40000"
	fl=$(cat "/sys/class/mtd/mtd$i/flags" 2>/dev/null)
	case "$want" in
	ro) [ -n "$fl" ] && [ $((fl & 0x400)) -eq 0 ] || zt_die "mtd$i \"$name\" must be read-only" ;;
	rw) [ -n "$fl" ] && [ $((fl & 0x400)) -ne 0 ] || zt_die "mtd$i \"$name\" must be writable" ;;
	esac
	ZT_IDX=$i
}

# Only in the RAM transit: initramfs root, nothing from flash mounted.
zt_check_ram_root() {
	local fstype
	[ -e /proc/device-tree/chosen/linux,initrd-start ] ||
		zt_die "not booted with an initrd: run this only in the RAM transit system"
	fstype=$(awk '$2 == "/" { t = $3 } END { print t }' /proc/mounts)
	case "$fstype" in
	rootfs | tmpfs | ramfs) ;;
	*) zt_die "/ is $fstype, not a RAM root: run this only in the RAM transit system" ;;
	esac
	grep -qE '^(ubi|/dev/mtdblock|mtd:)' /proc/mounts &&
		zt_die "something from flash is mounted (see /proc/mounts)"
	return 0
}

zt_check_no_ubi() {
	local d
	for d in /sys/class/ubi/ubi[0-9]*; do
		[ -e "$d" ] || continue
		case "${d##*/}" in *_*) continue ;; esac
		zt_die "a UBI device is attached (${d##*/}); this transit must not attach UBI. Reboot into the transit and retry"
	done
	return 0
}

# Board + 464 MiB layout; sets ZT_ENV ZT_KERN ZT_UBI (mtd indexes).
zt_check_layout() {
	local b
	b=$(cat /tmp/sysinfo/board_name 2>/dev/null)
	[ "$b" = "zte,g100s-17n3" ] || zt_die "board_name is '${b:-?}', not zte,g100s-17n3"
	[ -x "$ZT_HELPER" ] || zt_die "$ZT_HELPER missing or not executable"
	"$ZT_HELPER" layout >/dev/null || zt_die "zwrt-nandblk layout gate failed (see above)"
	zt_mtd rescue >/dev/null && zt_die "a \"rescue\" partition exists: Heroicus rescue layout, not supported"
	zt_check_part u-boot-env 0x80000 0x300000 rw; ZT_ENV=$ZT_IDX
	zt_check_part kernel 0x1000000 0x1c00000 rw; ZT_KERN=$ZT_IDX
	zt_check_part ubi 0x1d000000 0x2c00000 rw; ZT_UBI=$ZT_IDX
	zt_check_part "parameter tags" 0x400000 0x600000 ro
	zt_check_part wlan 0x400000 0xa00000 ro
	zt_check_part u-boot 0x300000 0x0 ro
	return 0
}

# env PEB must be good; write a single-sector fw_env.config (never the 2nd PEB)
zt_fwenv_cfg() {
	"$ZT_HELPER" info "mtd$ZT_ENV" > "$ZT_WORK/env.info" || zt_die "cannot read u-boot-env info"
	grep -qx 'bad 0x300000' "$ZT_WORK/env.info" &&
		zt_die "the U-Boot env PEB 0x300000 is a bad block; stopping (no skipping, no shifting)"
	ZT_CFG=$ZT_WORK/fw_env.config
	printf '/dev/mtd%s 0x0 0x20000 0x40000 1\n' "$ZT_ENV" > "$ZT_CFG"
}

# zt_env KEY: value from the env on flash (exit 1 if missing)
zt_env() { "$ZT_HELPER" env-get "mtd$ZT_ENV" 0 "$1" 2>/dev/null; }

zt_env_crc() {
	"$ZT_HELPER" env-check "mtd$ZT_ENV" 0 >/dev/null || zt_die "U-Boot env CRC is bad or unreadable"
}

# zt_env_dump FILE: the 0x20000-byte env as it is on flash now (ECC-checked read)
zt_env_dump() {
	"$ZT_HELPER" read "mtd$ZT_ENV" 0 0x20000 --padbad > "$1" ||
		zt_die "cannot read the current U-Boot env"
	[ "$(zt_size "$1")" = $((0x20000)) ] || zt_die "short read of the current U-Boot env"
}

# zt_env_put TAG NEW CUR: put NEW (0x20000 bytes, good CRC) into the only env
# PEB. Never with plain fw_setenv: that erases the PEB with no read-back and no
# way back. zwrt-nandblk env-write refuses unless the flash still holds CUR,
# tries twice, and puts the old PEB back if both tries fail. Afterwards the env
# is read back here once more. A failure that left the old env in place says
# so (rerun is safe); every other failure says do NOT reboot.
zt_env_put() {
	local tag="$1" new="$2" cur="$3" rc now
	"$ZT_HELPER" env-write "mtd$ZT_ENV" 0 "$new" --expect-cur "$cur"
	rc=$?
	now=$("$ZT_HELPER" read "mtd$ZT_ENV" 0 0x20000 --padbad --sha256 2>/dev/null)
	if [ "$rc" = 0 ] && [ -n "$now" ] && [ "$now" = "$(zt_sha "$new")" ] &&
		"$ZT_HELPER" env-check "mtd$ZT_ENV" 0 >/dev/null 2>&1; then
		return 0
	fi
	if [ -n "$now" ] && [ "$now" = "$(zt_sha "$cur")" ] &&
		"$ZT_HELPER" env-check "mtd$ZT_ENV" 0 >/dev/null 2>&1; then
		zt_die "$tag: env-write failed (exit $rc); the env on flash is still the one from before this step (read back, CRC good), so nothing changed. Find the cause above and rerun"
	fi
	ZT_DIE_HINT="The U-Boot env PEB at 0x300000 is neither the old nor the new env. Do NOT reboot or power off: U-Boot would fall back to its built-in env and may not reach the transit (then only a serial console helps). Keep this shell open and try: $ZT_HELPER read mtd$ZT_ENV 0 0x20000 --padbad > $ZT_WORK/env_now.bin && $ZT_HELPER env-write mtd$ZT_ENV 0 $new --expect-cur $ZT_WORK/env_now.bin ; if that read reports an ECC error, env-write refuses as well and the PEB cannot be repaired from here: get the serial console ready and ask for help.${ZT_DIE_HINT:+ $ZT_DIE_HINT}"
	zt_die "$tag: env-write (exit $rc) left an unexpected env on flash"
}

# zt_bad_count MTDIDX -> number of bad blocks (helper info)
zt_bad_count() {
	"$ZT_HELPER" info "mtd$1" | awk '$1 == "badblocks" { print $2 }'
}

# zt_pin_check FILE: -s is plain HTTP, so the file list fetched over it only
# guards against corruption. With --sha256 it must have that SHA-256
# (sha256sum of the file on the PC); without, say so.
zt_pin_check() {
	local got
	got=$(zt_sha "$1")
	if [ -n "$ZT_PIN" ]; then
		[ "$got" = "$ZT_PIN" ] ||
			zt_die "${1##*/} SHA-256 is $got, --sha256 says $ZT_PIN: not the file from your PC, stopping"
		# stderr: zt_sums runs inside $(zt_get ...)
		zt_log "${1##*/} matches --sha256" >&2
	else
		zt_warn "${1##*/} came over plain HTTP and is not authenticated (SHA-256 $got); compare it with 'sha256sum ${1##*/}' on the PC, or rerun with --sha256 <that value>, or use --dir"
	fi
}

# Where files come from: -s HOST:PORT (HTTP from the PC kit) or --dir DIR.
# zt_get NAME -> path of a verified local copy (against SHA256SUMS)
zt_sums() {
	[ -s "$ZT_WORK/SHA256SUMS" ] && { [ -z "$ZT_SRC" ] || zt_pin_check "$ZT_WORK/SHA256SUMS"; return 0; }
	if [ -n "$ZT_SRC" ]; then
		wget -q -O "$ZT_WORK/SHA256SUMS" "http://$ZT_SRC/SHA256SUMS" ||
			zt_die "cannot download http://$ZT_SRC/SHA256SUMS (is 'zttl.sh serve' running?)"
		zt_pin_check "$ZT_WORK/SHA256SUMS"
	else
		[ -f "$ZT_DIR/SHA256SUMS" ] || zt_die "$ZT_DIR/SHA256SUMS missing (copy it with the files)"
		cp "$ZT_DIR/SHA256SUMS" "$ZT_WORK/SHA256SUMS"
	fi
}

zt_sum_of() {
	awk -v n="$1" '{ f = $2; sub(/^\*/, "", f) } f == n { print $1; exit }' "$ZT_WORK/SHA256SUMS"
}

zt_get() {
	local name="$1" want got dst
	zt_sums
	want=$(zt_sum_of "$name")
	[ -n "$want" ] || zt_die "$name is not listed in SHA256SUMS"
	if [ -n "$ZT_SRC" ]; then
		dst=$ZT_WORK/$name
		if [ ! -f "$dst" ] || [ "$(zt_sha "$dst")" != "$want" ]; then
			rm -f "$dst"
			wget -q -O "$dst" "http://$ZT_SRC/$name" || zt_die "download of $name failed"
		fi
	else
		dst=$ZT_DIR/$name
		[ -f "$dst" ] || zt_die "$dst missing"
	fi
	got=$(zt_sha "$dst")
	[ "$got" = "$want" ] || zt_die "$name SHA-256 mismatch (got $got, want $want)"
	echo "$dst"
}

# zt_fetch_url PATH DEST: plain download (manifest-checked by the caller)
zt_fetch_url() {
	rm -f "$2"
	wget -q -O "$2" "http://$ZT_SRC/$1" || zt_die "download of $1 failed"
}

zt_tmp_free_kb() { df -k /tmp | awk 'NR == 2 { print $4 }'; }

# Parse "-s HOST:PORT", "--dir DIR"; leaves the rest in ZT_REST
zt_check_src() {
	case "$ZT_PIN" in
	'') ;;
	*[!0-9a-f]*) zt_die "--sha256 takes 64 lowercase hex digits" ;;
	*) [ "${#ZT_PIN}" -eq 64 ] || zt_die "--sha256 takes 64 lowercase hex digits" ;;
	esac
	if [ -n "$ZT_SRC" ]; then
		case "$ZT_SRC" in
		*[!A-Za-z0-9.:-]* | '') zt_die "bad -s value '$ZT_SRC' (use HOST:PORT, e.g. 192.168.1.100:8000)" ;;
		esac
		case "$ZT_SRC" in *:*) ;; *) ZT_SRC=$ZT_SRC:8000 ;; esac
	elif [ -z "$ZT_DIR" ]; then
		zt_die "give -s HOST:PORT (PC running 'zttl.sh serve') or --dir DIR"
	fi
	mkdir -p "$ZT_WORK"
}
