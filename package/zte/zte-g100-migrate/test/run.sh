#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# End-to-end test of zwrt-nandblk on file-backed fake flash (see fakemtd.c).
# Runs on a Linux host (build box or WSL) with gcc, python3 and the kernel
# mtd-user.h header (linux-libc-dev):
#   bash test/run.sh [workdir]
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
WORK=${1:-$(mktemp -d /tmp/zwrt-nandblk-test.XXXXXX)}
R=$WORK/fake
TOOL=$WORK/zwrt-nandblk
SHIM=$WORK/fakemtd.so
pass=0 fail=0

ok()  { pass=$((pass + 1)); printf '  ok    %s\n' "$1"; }
bad() { fail=$((fail + 1)); printf '  FAIL  %s\n' "$1"; }
t()   { if eval "$2"; then ok "$1"; else bad "$1"; fi; }
rc()  { "$@" >/dev/null 2>&1; echo $?; }

mkdir -p "$WORK"
# -O0 and no fortify: __open_2 / __pread_chk would bypass the LD_PRELOAD shim
gcc -std=c11 -D_GNU_SOURCE -O0 -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0 -Wall -Wextra \
	-o "$TOOL" "$HERE/../src/zwrt-nandblk.c" || exit 1
gcc -std=c11 -D_GNU_SOURCE -O1 -Wall -shared -fPIC -o "$SHIM" "$HERE/fakemtd.c" -ldl || exit 1

nb() { LD_PRELOAD=$SHIM FAKE_ROOT=$R "$TOOL" "$@"; }
sha() { sha256sum "$1" | cut -d' ' -f1; }
ffile() { python3 -c 'import sys; open(sys.argv[1], "wb").write(b"\xff" * int(sys.argv[2], 0))' "$1" "$2"; }
rnd() { python3 -c 'import os, sys; open(sys.argv[1], "wb").write(os.urandom(int(sys.argv[2], 0)))' "$1" "$2"; }

# mkpart IDX NAME OFFSET SIZE [content: ff|sparse]
mkpart() {
	local d=$R/sys/class/mtd/mtd$1
	mkdir -p "$d" "$R/dev"
	echo "$2" > "$d/name"
	printf '%d\n' "$3" > "$d/offset"
	printf '%d\n' "$4" > "$d/size"
	echo 262144 > "$d/erasesize"
	echo 4096 > "$d/writesize"
	case "${5:-ff}" in
	ff) ffile "$R/dev/mtd$1" "$4" ;;
	sparse) truncate -s "$(( $4 ))" "$R/dev/mtd$1" ;;
	none) ;;
	esac
}

stock() {
	rm -rf "$R"; mkdir -p "$R/proc" "$R/sys/class/ubi"
	mkpart 0 "whole flash" 0 0x20000000 none
	mkpart 1 u-boot 0 0x380000
	mkpart 2 others 0x380000 0x280000 none
	mkpart 3 "parameter tags" 0x600000 0x400000
	mkpart 4 wlan 0xa00000 0x400000 none
	mkpart 9 kernel1 0x1c00000 0x4000000
	mkpart 10 kernel2 0x5c00000 0x4000000
	mkpart 11 plugin_data 0xdc00000 0x12000000 none
	mkpart 12 rootfs1 0x2200000 0x3a00000 none
	mkpart 13 rootfs2 0x5700000 0x4000000 none
	echo "console=ttyAMA0,115200n8 root=/dev/mtdblock12 ro rootfstype=jffs2 mem=512M" > "$R/proc/cmdline"
	printf '/dev/root / jffs2 ro 0 0\n/dev/mtdblock12 / jffs2 ro 0 0\nubi0:plugin /plugin ubifs rw 0 0\ntmpfs /tmp tmpfs rw 0 0\n' > "$R/proc/mounts"
	mkdir -p "$R/sys/class/ubi/ubi0"; echo 11 > "$R/sys/class/ubi/ubi0/mtd_num"
	unset FAKE_BAD FAKE_WRITE_FAIL FAKE_ERASE_FAIL FAKE_ECC_FAIL FAKE_WLOG
}

zwrt() {
	rm -rf "$R"; mkdir -p "$R/proc/device-tree" "$R/sys/class/ubi"
	mkpart 0 u-boot 0 0x300000
	mkpart 1 u-boot-env 0x300000 0x80000
	mkpart 3 "parameter tags" 0x600000 0x400000 none
	mkpart 4 wlan 0xa00000 0x400000 none
	mkpart 7 kernel 0x1c00000 0x1000000
	mkpart 8 ubi 0x2c00000 0x1d000000 sparse
	printf 'zte,g100s-17n3\0zte,zx279133\0' > "$R/proc/device-tree/compatible"
	echo "earlycon console=ttyAMA0,115200n8 rootfstype=squashfs ro rootwait" > "$R/proc/cmdline"
	printf 'rootfs / rootfs rw 0 0\ntmpfs /tmp tmpfs rw 0 0\n' > "$R/proc/mounts"
	unset FAKE_BAD FAKE_WRITE_FAIL FAKE_ERASE_FAIL FAKE_ECC_FAIL FAKE_WLOG
}

# mkenv OUT [k=v ...] : 0x20000 U-Boot env with CRC
mkenv() {
	python3 - "$@" <<'EOF'
import struct, sys, zlib
out = sys.argv[1]
kv = dict(a.split("=", 1) for a in sys.argv[2:])
body = b"".join(f"{k}={kv[k]}".encode() + b"\0" for k in sorted(kv)) + b"\0"
body = body.ljust(0x20000 - 4, b"\0")
open(out, "wb").write(struct.pack("<I", zlib.crc32(body) & 0xffffffff) + body)
EOF
}

# mkfit OUT [--no-initrd] [--ubi] [--compat C] [--pad N]
mkfit() {
	python3 - "$@" <<'EOF'
import struct, sys
args = sys.argv[2:]
compat = "zte,g100s-17n3"
if "--compat" in args:
    compat = args[args.index("--compat") + 1]
pad = int(args[args.index("--pad") + 1], 0) if "--pad" in args else 0

class FDT:
    def __init__(s): s.st = b""; s.strs = b""
    def off(s, n):
        n = n.encode() + b"\0"
        i = s.strs.find(n)
        if i < 0: i = len(s.strs); s.strs += n
        return i
    def begin(s, name):
        n = name.encode() + b"\0"; n += b"\0" * (-len(n) % 4)
        s.st += struct.pack(">I", 1) + n
    def end(s): s.st += struct.pack(">I", 2)
    def prop(s, name, val):
        s.st += struct.pack(">III", 3, len(val), s.off(name)) + val + b"\0" * (-len(val) % 4)
    def blob(s):
        st = s.st + struct.pack(">I", 9)
        hdr = 40; rsv = 16
        o_st = hdr + rsv; o_str = o_st + len(st); total = o_str + len(s.strs)
        h = struct.pack(">10I", 0xd00dfeed, total, o_st, o_str, hdr, 17, 16, 0, len(s.strs), len(st))
        return h + b"\0" * rsv + st + s.strs

d = FDT(); d.begin(""); d.prop("compatible", compat.encode() + b"\0zte,zx279133\0")
d.begin("flash")
if "--ubi" in args:
    d.begin("ubi"); d.prop("compatible", b"linux,ubi\0"); d.end()
d.end(); d.end()
dtb = d.blob()

f = FDT(); f.begin(""); f.prop("description", b"test\0"); f.begin("images")
f.begin("kernel-1"); f.prop("data", b"K" * (4096 + pad)); f.end()
if "--no-initrd" not in args:
    f.begin("initrd-1"); f.prop("data", b"I" * 8192); f.end()
f.begin("fdt-1"); f.prop("data", dtb); f.end()
f.end(); f.begin("configurations"); f.begin("config-1"); f.prop("kernel", b"kernel-1\0"); f.end(); f.end(); f.end()
open(sys.argv[1], "wb").write(f.blob())
EOF
}

echo "== stock layout: gates"
stock
t "layout is stock"                      '[ "$(nb layout 2>/dev/null)" = "layout stock" ]'
t "info lists name and offset"           'nb info mtd10 | grep -qx "offset 0x5c00000"'
rnd "$WORK/itb" 0x34f123
t "write-seq to the running slot kernel1 is refused" '[ "$(rc nb write-seq mtd9 0 "$WORK/itb")" = 2 ]'
t "kernel1 untouched"                    '[ "$(sha "$R/dev/mtd9")" = "$(python3 -c "import hashlib;print(hashlib.sha256(b\"\xff\"*0x4000000).hexdigest())")" ]'
t "write-seq to u-boot is refused"       '[ "$(rc nb write-seq mtd1 0 "$WORK/itb")" = 2 ]'
t "write-seq to parameter tags is refused" '[ "$(rc nb write-seq mtd3 0 "$WORK/itb")" = 2 ]'
t "write-seq of a >16 MiB file is refused" 'rnd "$WORK/big" 0x1000001; [ "$(rc nb write-seq mtd10 0 "$WORK/big")" = 2 ]'

echo "== stock: write-seq into the free slot kernel2"
export FAKE_BAD="10:0x80000"
out=$(nb write-seq mtd10 0 "$WORK/itb" 2>&1); r=$?
t "write-seq succeeds around a bad block ($r)" '[ $r -eq 0 ] && echo "$out" | grep -q "skipped_bad 1"'
t "skipbad read-back equals the file"    '[ "$(nb read mtd10 0 $(stat -c %s "$WORK/itb") --skipbad --sha256)" = "$(sha "$WORK/itb")" ]'
t "padbad read-back does not (data shifted past the bad block)" '[ "$(nb read mtd10 0 $(stat -c %s "$WORK/itb") --padbad --sha256)" != "$(sha "$WORK/itb")" ]'
t "the bad block itself was not erased/written" 'python3 -c "import sys;d=open(sys.argv[1],\"rb\").read();sys.exit(d[0x80000:0xc0000]!=b\"\xff\"*0x40000)" "$R/dev/mtd10"'
unset FAKE_BAD

echo "== stock: refusals that leave flash untouched"
before=$(sha "$R/dev/mtd10")
export FAKE_BAD=$(python3 -c 'print(",".join("10:%#x" % (i * 0x40000) for i in range(0, 60)))')
t "not enough good blocks: refused"      '[ "$(rc nb write-seq mtd10 0 "$WORK/itb")" = 2 ]'
unset FAKE_BAD
printf '/dev/mtdblock10 /mnt jffs2 ro 0 0\n' >> "$R/proc/mounts"
t "mounted kernel2: refused"             '[ "$(rc nb write-seq mtd10 0 "$WORK/itb")" = 2 ]'
sed -i '/mtdblock10/d' "$R/proc/mounts"
echo 10 > "$R/sys/class/ubi/ubi0/mtd_num"
t "UBI attached on kernel2: refused"     '[ "$(rc nb write-seq mtd10 0 "$WORK/itb")" = 2 ]'
echo 11 > "$R/sys/class/ubi/ubi0/mtd_num"
t "kernel2 unchanged by the refusals"    '[ "$(sha "$R/dev/mtd10")" = "$before" ]'

echo "== stock: failures during the write"
export FAKE_WRITE_FAIL="10:0x100000"
t "write failure: exit 4"                '[ "$(rc nb write-seq mtd10 0 "$WORK/itb")" = 4 ]'
unset FAKE_WRITE_FAIL
export FAKE_ERASE_FAIL="10:0x40000"
t "erase failure: exit 4"                '[ "$(rc nb write-seq mtd10 0 "$WORK/itb")" = 4 ]'
unset FAKE_ERASE_FAIL

echo "== stock: env"
mkenv "$WORK/env_stock" bootcmd=zxboot bootdelay=1 ethaddr=00:00:00:00:00:00 mtdids=nand0=spi-nand0
python3 - "$R/dev/mtd1" "$WORK/env_stock" <<'EOF'
import sys
f = open(sys.argv[1], "r+b"); f.seek(0x300000); f.write(open(sys.argv[2], "rb").read())
f.seek(0x320000); f.write(b"\x5a" * 0x20000)   # second half must be preserved
EOF
mkenv "$WORK/env_new" bootcmd="run zwrt_disarm zwrt_save zwrt_load_k zwrt_boot; zxboot" bootdelay=1 \
	ethaddr=00:00:00:00:00:00 mtdids=nand0=spi-nand0 zwrt_boot="bootm 0x88000000#config-1"
nb read mtd1 0x300000 0x20000 --padbad > "$WORK/env_cur"
t "env-check on flash"                   'nb env-check mtd1 0x300000 | grep -q "vars 4"'
t "env-get bootcmd"                      '[ "$(nb env-get mtd1 0x300000 bootcmd)" = zxboot ]'
t "env-get of a missing key fails"       '[ "$(rc nb env-get mtd1 0x300000 nokey)" = 1 ]'
before=$(sha "$R/dev/mtd1")
t "env-write with a wrong --expect-cur is refused" '[ "$(rc nb env-write mtd1 0x300000 "$WORK/env_new" --expect-cur "$WORK/env_new")" = 2 ]'
cp "$WORK/env_new" "$WORK/env_badcrc"; printf 'X' | dd of="$WORK/env_badcrc" bs=1 seek=100 conv=notrunc 2>/dev/null
t "env-write of a bad-CRC env is refused" '[ "$(rc nb env-write mtd1 0x300000 "$WORK/env_badcrc" --expect-cur "$WORK/env_cur")" = 2 ]'
t "env-write below 0x300000 is refused"  '[ "$(rc nb env-write mtd1 0x2c0000 "$WORK/env_new" --expect-cur "$WORK/env_cur")" = 2 ]'
export FAKE_BAD="1:0x300000"
t "env-write on a bad env PEB is refused" '[ "$(rc nb env-write mtd1 0x300000 "$WORK/env_new" --expect-cur "$WORK/env_cur")" = 2 ]'
unset FAKE_BAD
t "mtd1 unchanged by the refusals"       '[ "$(sha "$R/dev/mtd1")" = "$before" ]'
t "env-write succeeds"                   'nb env-write mtd1 0x300000 "$WORK/env_new" --expect-cur "$WORK/env_cur" >/dev/null 2>&1'
t "new env on flash"                     '[ "$(nb read mtd1 0x300000 0x20000 --padbad --sha256)" = "$(sha "$WORK/env_new")" ]'
t "second half of the env PEB preserved" 'python3 -c "import sys;d=open(sys.argv[1],\"rb\").read();sys.exit(d[0x320000:0x340000]!=b\"\x5a\"*0x20000)" "$R/dev/mtd1"'
t "U-Boot body untouched"                'python3 -c "import sys;d=open(sys.argv[1],\"rb\").read();sys.exit(d[:0x300000]!=b\"\xff\"*0x300000)" "$R/dev/mtd1"'

echo "== stock: physical writes (no shifting)"
python3 - "$WORK/slice" <<'EOF'
import os, sys
b = bytearray(b"\xff" * 0x1000000)
for i in range(64):
    if i in (5, 9):            # 5: placeholder for a bad block, 9: empty PEB
        continue
    used = 0x1000 if i == 7 else 0x40000   # PEB 7: one page of data, rest erased
    b[i * 0x40000:i * 0x40000 + used] = os.urandom(used)
open(sys.argv[1], "wb").write(b)
EOF
export FAKE_BAD="10:0x180000"            # PEB 6 has data in the file
before=$(sha "$R/dev/mtd10")
t "write-phys: bad block with data in the file is refused" '[ "$(rc nb write-phys mtd10 0 "$WORK/slice")" = 2 ]'
t "kernel2 untouched"                    '[ "$(sha "$R/dev/mtd10")" = "$before" ]'
export FAKE_BAD="10:0x140000"            # PEB 5 is a 0xFF placeholder
export FAKE_WLOG=$WORK/wlog; : > "$FAKE_WLOG"
t "write-phys around a placeholder bad block" 'nb write-phys mtd10 0 "$WORK/slice" >/dev/null 2>&1'
t "PEB 7 got exactly one page write (0xFF pages not programmed)" '[ "$(grep -cE "^10 0x1c[0-9a-f]{4}$" "$FAKE_WLOG")" = 1 ]'
t "PEB 9 (all 0xFF) got no page write"   '! grep -qE "^10 0x24[0-9a-f]{4}$" "$FAKE_WLOG"'
unset FAKE_WLOG
t "verify-phys reports identical"        'nb verify-phys mtd10 0 "$WORK/slice" | grep -q "^OK"'
t "padbad read equals the file (no shift)" '[ "$(nb read mtd10 0 0x1000000 --padbad --sha256)" = "$(sha "$WORK/slice")" ]'
printf 'Z' | dd of="$R/dev/mtd10" bs=1 seek=$((0x300000 + 17)) conv=notrunc 2>/dev/null
t "verify-phys finds a changed PEB"      'nb verify-phys mtd10 0 "$WORK/slice" | grep -qx "differ 0x5f00000"'
unset FAKE_BAD
t "write-phys outside the data area (u-boot) is refused" 'ffile "$WORK/peb" 0x40000; [ "$(rc nb write-phys mtd1 0 "$WORK/peb")" = 2 ]'

echo "== stock: uncorrectable ECC"
export FAKE_ECC_FAIL="10:0x80000"
t "read exits 3 on an ECC error"         '[ "$(rc nb read mtd10 0 0x100000 --padbad)" = 3 ]'
t "read --allow-ecc keeps going, exits 3" 'n=$(nb read mtd10 0 0x100000 --padbad --allow-ecc 2>/dev/null | wc -c); [ "$n" = 1048576 ]'
t "verify-phys exits 3 on an ECC error"  '[ "$(rc nb verify-phys mtd10 0 "$WORK/slice")" = 3 ]'
unset FAKE_ECC_FAIL

echo "== FIT checks"
mkfit "$WORK/fit.itb"
mkfit "$WORK/fit-noinitrd.itb" --no-initrd
mkfit "$WORK/fit-ubi.itb" --ubi
mkfit "$WORK/fit-other.itb" --compat zte,g7615av5
mkfit "$WORK/fit-big.itb" --pad 0xf00000
FC="--max 0xf00000 --need initrd-1 --compat zte,g100s-17n3 --forbid linux,ubi"
t "good transit FIT passes"              'nb fit-check "$WORK/fit.itb" $FC >/dev/null'
t "FIT without initrd-1 fails"           '[ "$(rc nb fit-check "$WORK/fit-noinitrd.itb" $FC)" = 1 ]'
t "FIT with linux,ubi fails"             '[ "$(rc nb fit-check "$WORK/fit-ubi.itb" $FC)" = 1 ]'
t "FIT for another board fails"          '[ "$(rc nb fit-check "$WORK/fit-other.itb" $FC)" = 1 ]'
t "FIT over 0xf00000 fails"              '[ "$(rc nb fit-check "$WORK/fit-big.itb" $FC)" = 1 ]'
t "random data fails"                    '[ "$(rc nb fit-check "$WORK/itb" $FC)" = 1 ]'

echo "== ZWRT / transit layout"
zwrt
t "layout is zwrt"                       '[ "$(nb layout 2>/dev/null)" = "layout zwrt" ]'
t "write-seq into kernel"                'nb write-seq mtd7 0 "$WORK/itb" >/dev/null 2>&1'
t "kernel read-back"                     '[ "$(nb read mtd7 0 $(stat -c %s "$WORK/itb") --skipbad --sha256)" = "$(sha "$WORK/itb")" ]'
t "write-phys into ubi"                  'nb write-phys mtd8 0x3000000 "$WORK/slice" >/dev/null 2>&1'
mkdir -p "$R/sys/class/ubi/ubi0"; echo 8 > "$R/sys/class/ubi/ubi0/mtd_num"
t "write-phys into an attached ubi is refused" '[ "$(rc nb write-phys mtd8 0x3000000 "$WORK/slice")" = 2 ]'
t "write-seq into kernel still allowed with ubi attached" 'nb write-seq mtd7 0 "$WORK/itb" >/dev/null 2>&1'
rm -rf "$R/sys/class/ubi/ubi0"
python3 - "$R/dev/mtd1" "$WORK/env_new" <<'EOF'
import sys
f = open(sys.argv[1], "r+b"); f.write(open(sys.argv[2], "rb").read())
EOF
nb read mtd1 0 0x20000 --padbad > "$WORK/env_cur2"
t "env-write via u-boot-env +0"          'nb env-write mtd1 0 "$WORK/env_stock" --expect-cur "$WORK/env_cur2" >/dev/null 2>&1'
t "env is the stock env again"           '[ "$(nb env-get mtd1 0 bootcmd)" = zxboot ]'
t "write-seq into u-boot-env is refused" '[ "$(rc nb write-seq mtd1 0 "$WORK/env_new")" = 2 ]'
t "env-write at u-boot-env +0x40000 is refused" '[ "$(rc nb env-write mtd1 0x40000 "$WORK/env_stock" --expect-cur "$WORK/env_cur2")" = 2 ]'
printf 'zte,g7615av5\0' > "$R/proc/device-tree/compatible"
t "another board fails the gate"         '[ "$(rc nb write-seq mtd7 0 "$WORK/itb")" = 2 ]'
printf 'zte,g100s-17n3\0' > "$R/proc/device-tree/compatible"
mkpart 9 rescue 0x1fb00000 0x100000 none
t "a rescue partition fails the gate"    '[ "$(rc nb write-seq mtd7 0 "$WORK/itb")" = 2 ]'

echo
echo "passed $pass, failed $fail"
[ "$fail" -eq 0 ]
