#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Host test for files/95_zte-roompon-wan with a real uci binary on a temp
# config dir. Usage: test_uci_defaults.sh <path to uci>
set -u
UCI_BIN=${1:-uci}
HERE=$(cd "$(dirname "$0")" && pwd)
SCRIPT=$HERE/../files/95_zte-roompon-wan
T=$(mktemp -d)
fails=0

mkdir "$T/bin" "$T/etc" "$T/save"
cat > "$T/bin/uci" <<EOF
#!/bin/sh
exec "$UCI_BIN" -c "$T/etc" -t "$T/save" "\$@"
EOF
chmod +x "$T/bin/uci"

setup() {	# <wan_interface or -> <network has wan: 0/1>
	rm -f "$T/etc/"*
	printf "config roompon 'global'\n" > "$T/etc/zte_roompon"
	[ "$1" = - ] || printf "\toption wan_interface '%s'\n" "$1" >> "$T/etc/zte_roompon"
	printf "config interface 'lan'\n\toption proto 'static'\n" > "$T/etc/network"
	[ "$2" = 1 ] && printf "config interface 'wan'\n\toption proto 'dhcp'\n" >> "$T/etc/network"
	:
}

run() {
	PATH="$T/bin:$PATH" sh "$SCRIPT"
}

expect() {	# <name> <wanted wan_interface or ->
	got=$(PATH="$T/bin:$PATH" uci -q get zte_roompon.global.wan_interface || echo -)
	if [ "$got" = "$2" ]; then
		echo "ok    $1"
	else
		echo "FAIL  $1: got '$got', want '$2'"
		fails=$((fails + 1))
	fi
}

setup wan 0; run; rc=$?
[ $rc -eq 0 ] || { echo "FAIL  exit $rc"; fails=$((fails + 1)); }
expect "'wan', no network.wan -> auto" auto
run; expect "second run keeps auto" auto

setup wan 1; run; expect "'wan', network.wan exists -> unchanged" wan
run; expect "second run still unchanged" wan
setup auto 0; run; expect "'auto' unchanged" auto
setup wan6 0; run; expect "other name unchanged" wan6
setup - 0; run; expect "option absent stays absent" -

# network.wan of another type does not count as an interface
setup wan 0
printf "config device 'wan'\n\toption name 'eth1'\n" >> "$T/etc/network"
run; expect "'wan' only a device section -> auto" auto

rm -rf "$T"
echo "$fails failure(s)"
[ $fails -eq 0 ]
