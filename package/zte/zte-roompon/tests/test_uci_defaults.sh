#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Host test for files/95_zte-roompon-migrate with a real uci binary on a
# temp config dir. Usage: test_uci_defaults.sh <path to uci>
set -u
UCI_BIN=${1:-uci}
HERE=$(cd "$(dirname "$0")" && pwd)
SCRIPT=$HERE/../files/95_zte-roompon-migrate
T=$(mktemp -d)
fails=0

mkdir "$T/bin" "$T/etc" "$T/save"
cat > "$T/bin/uci" <<EOF
#!/bin/sh
exec "$UCI_BIN" -c "$T/etc" -t "$T/save" "\$@"
EOF
chmod +x "$T/bin/uci"

setup() {	# <wan_interface or -> <mf_timeout or ->
	rm -f "$T/etc/"*
	printf "config roompon 'global'\n\toption enabled '1'\n" > "$T/etc/zte_roompon"
	[ "$1" = - ] || printf "\toption wan_interface '%s'\n" "$1" >> "$T/etc/zte_roompon"
	[ "$2" = - ] || printf "\toption mf_timeout '%s'\n" "$2" >> "$T/etc/zte_roompon"
	:
}

run() {
	PATH="$T/bin:$PATH" sh "$SCRIPT"
	rc=$?
	[ $rc -eq 0 ] || { echo "FAIL  exit $rc"; fails=$((fails + 1)); }
}

get() {
	PATH="$T/bin:$PATH" uci -q get "zte_roompon.global.$1" || echo -
}

expect() {	# <name> <wanted wan_interface or -> <wanted mf_timeout or ->
	w=$(get wan_interface)
	m=$(get mf_timeout)
	e=$(get enabled)
	if [ "$w" = "$2" ] && [ "$m" = "$3" ] && [ "$e" = 1 ]; then
		echo "ok    $1"
	else
		echo "FAIL  $1: wan_interface '$w' (want '$2'), mf_timeout '$m' (want '$3'), enabled '$e'"
		fails=$((fails + 1))
	fi
}

for w in auto wan wan6 ''; do
	setup "$w" -; run; expect "wan_interface '$w' deleted" - -
done
setup - -; run; expect "nothing set: nothing added" - -

setup - 10; run; expect "mf_timeout 10 (old default) -> 6" - 6
run; expect "second run keeps 6" - 6
setup - 6; run; expect "mf_timeout 6 unchanged" - 6
setup - 15; run; expect "mf_timeout 15 (user value) unchanged" - 15
setup - 2; run; expect "mf_timeout 2 (user value) unchanged" - 2

setup auto 10; run; expect "both migrated in one run" - 6
[ "$(get cfg_rev)" = 2 ] && echo "ok    cfg_rev 2 set" ||
	{ echo "FAIL  cfg_rev '$(get cfg_rev)' (want 2)"; fails=$((fails + 1)); }
# after the migration, a user's own 10 stays (uci-defaults rerun on sysupgrade)
PATH="$T/bin:$PATH" uci set zte_roompon.global.mf_timeout=10
PATH="$T/bin:$PATH" uci commit zte_roompon
run; expect "cfg_rev 2: user mf_timeout 10 kept" - 10
setup - 10
PATH="$T/bin:$PATH" uci set zte_roompon.global.cfg_rev=junk
PATH="$T/bin:$PATH" uci commit zte_roompon
run; expect "cfg_rev not a number: migrated" - 6
setup auto 10; run; expect "re-setup for the second-run check" - 6
cp "$T/etc/zte_roompon" "$T/before"
run
if cmp -s "$T/before" "$T/etc/zte_roompon"; then
	echo "ok    second run leaves the file as it is"
else
	echo "FAIL  second run changed the file"
	fails=$((fails + 1))
fi

# no config file, or no global section: exits 0, creates nothing
rm -f "$T/etc/"*
run
if [ -e "$T/etc/zte_roompon" ]; then
	echo "FAIL  config created where there was none"
	fails=$((fails + 1))
else
	echo "ok    no config: nothing created"
fi
printf "config other 'x'\n\toption mf_timeout '10'\n" > "$T/etc/zte_roompon"
cp "$T/etc/zte_roompon" "$T/before"
run
if cmp -s "$T/before" "$T/etc/zte_roompon"; then
	echo "ok    no global section: file unchanged"
else
	echo "FAIL  no global section: file changed"
	fails=$((fails + 1))
fi

rm -rf "$T"
echo "$fails failure(s)"
[ $fails -eq 0 ]
