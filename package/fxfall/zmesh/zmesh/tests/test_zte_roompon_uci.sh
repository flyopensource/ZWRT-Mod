#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Host test with a real uci binary on a temp config dir:
#  - files/92-zmesh-roompon-migrate (zte_roompon.global -> zmesh.roompon)
#  - zmeshd.init: roompon_wanted, zmesh_mode, generate_roompon_conf
# Usage: test_zte_roompon_uci.sh <path to uci>   (python3 checks the JSON)
set -u
UCI_BIN=${1:-uci}
HERE=$(cd "$(dirname "$0")" && pwd)
SCRIPT=$HERE/../files/92-zmesh-roompon-migrate
INIT=$HERE/../files/zmeshd.init
T=$(mktemp -d)
fails=0

mkdir "$T/bin" "$T/etc" "$T/save" "$T/run"
cat > "$T/bin/uci" <<EOS
#!/bin/sh
exec "$UCI_BIN" -c "$T/etc" -t "$T/save" "\$@"
EOS
chmod +x "$T/bin/uci"
# /etc/init.d/zmeshd as the migration calls it: records the call
cat > "$T/bin/zmeshd.init" <<EOS
#!/bin/sh
echo "\$*" >> "$T/init.calls"
EOS
chmod +x "$T/bin/zmeshd.init"
export ZMESHD_INIT="$T/bin/zmeshd.init"
export ZMESH_ROOMPON_MARK="$T/mark"	# RoomPON built in
touch "$T/mark"
export UCI_CONFIG_DIR="$T/etc"
PATH="$T/bin:$PATH"

ok() { echo "ok    $1"; }
bad() { echo "FAIL  $1"; fails=$((fails + 1)); }
is() {	# <name> <got> <want>
	if [ "$2" = "$3" ]; then ok "$1"; else bad "$1: '$2' (want '$3')"; fi
}
get() { uci -q get "$1" || echo -; }

setup() {	# old zte_roompon body lines (printf format) or -
	rm -f "$T/etc/"*
	printf "config global 'global'\n\toption enabled '1'\n" > "$T/etc/zmesh"
	[ "$1" = - ] && return 0
	printf "config roompon 'global'\n$1" > "$T/etc/zte_roompon"
}
run() {
	rm -f "$T/init.calls"
	sh "$SCRIPT"
	rc=$?
	[ $rc -eq 0 ] || bad "exit $rc"
}

# 1. old settings carried over, old file removed
setup "\toption enabled '1'\n\toption require_fttr '0'\n\toption debug '2'\n\toption wan_interface 'wan'\n\toption mf_timeout '10'\n\toption oui 'AABBCC'\n\tlist master_cap '5'\n\tlist master_cap '44'\n\tlist extra_push '14:313b'\n"
run
is "type roompon" "$(get zmesh.roompon)" roompon
is "require_fttr copied" "$(get zmesh.roompon.require_fttr)" 0
is "debug copied" "$(get zmesh.roompon.debug)" 2
is "oui copied" "$(get zmesh.roompon.oui)" AABBCC
is "master_cap list copied" "$(get zmesh.roompon.master_cap)" "5 44"
is "extra_push list copied" "$(get zmesh.roompon.extra_push)" "14:313b"
is "wan_interface dropped" "$(get zmesh.roompon.wan_interface)" -
is "mf_timeout 10 (old default) -> 6" "$(get zmesh.roompon.mf_timeout)" 6
is "cfg_rev 2" "$(get zmesh.roompon.cfg_rev)" 2
[ -e "$T/etc/zte_roompon" ] && bad "old config file removed" || ok "old config file removed"
is "zmesh.global untouched" "$(get zmesh.global.enabled)" 1
is "Mesh on: zmeshd enable state left alone" "$(cat "$T/init.calls" 2>/dev/null)" ""
cp "$T/etc/zmesh" "$T/before"
run
cmp -s "$T/before" "$T/etc/zmesh" && ok "second run leaves zmesh as it is" ||
	bad "second run changed zmesh"
is "second run: zmeshd enable state left alone" "$(cat "$T/init.calls" 2>/dev/null)" ""

# 1b. from zte-roompon with Mesh off (older LuCI disabled zmeshd then):
# zmeshd enabled, Mesh stays off
setup "\toption debug '1'\n"
uci set zmesh.global.enabled=0; uci commit zmesh
run
is "Mesh off: zmeshd enabled" "$(cat "$T/init.calls" 2>/dev/null)" enable
is "Mesh off: Mesh stays off" "$(get zmesh.global.enabled)" 0

# 1c. RoomPON was off in zte_roompon: zmeshd enable state left alone
setup "\toption enabled '0'\n"
uci set zmesh.global.enabled=0; uci commit zmesh
run
is "RoomPON off: zmeshd not enabled" "$(cat "$T/init.calls" 2>/dev/null)" ""

# 1d. RoomPON not built in: zmeshd enable state left alone
setup "\toption debug '1'\n"
uci set zmesh.global.enabled=0; uci commit zmesh
rm -f "$T/mark"
run
is "no RoomPON marker: zmeshd not enabled" "$(cat "$T/init.calls" 2>/dev/null)" ""
touch "$T/mark"

# 2. old settings already migrated with cfg_rev 2: a user 10 stays
setup "\toption mf_timeout '10'\n\toption cfg_rev '2'\n"
run
is "cfg_rev 2: user mf_timeout 10 kept" "$(get zmesh.roompon.mf_timeout)" 10

# 3. fresh install: defaults
setup -
run
is "fresh: enabled 1" "$(get zmesh.roompon.enabled)" 1
is "fresh: require_fttr 1" "$(get zmesh.roompon.require_fttr)" 1
is "fresh: no mf_timeout" "$(get zmesh.roompon.mf_timeout)" -
is "fresh: zmeshd enable state left alone" "$(cat "$T/init.calls" 2>/dev/null)" ""

# 4. zmesh.roompon exists: it wins, the old file still goes
setup "\toption debug '1'\n"
uci set zmesh.roompon=roompon
uci set zmesh.roompon.debug=0
uci commit zmesh
run
is "existing zmesh.roompon wins" "$(get zmesh.roompon.debug)" 0
[ -e "$T/etc/zte_roompon" ] && bad "old file removed (existing section)" ||
	ok "old file removed (existing section)"

# 5. no zmesh config: nothing done
rm -f "$T/etc/"*
printf "config roompon 'global'\n\toption debug '1'\n" > "$T/etc/zte_roompon"
run
[ -e "$T/etc/zmesh" ] && bad "no zmesh: nothing created" || ok "no zmesh: nothing created"

# 6. init: wanted / mode / JSON
init_eval() {	# <shell code> run with the init's functions
	(
		. "$INIT" 2>/dev/null
		RUN_DIR=$T/run
		ROOMPON_CONF=$T/run/roompon-conf.json
		ROOMPON_MARK=$T/mark
		eval "$1"
	)
}
setup -
run
printf "config global 'global'\n\toption enabled '1'\n" > "$T/etc/zte_fttr"
touch "$T/mark"
is "mesh on: mode full" "$(init_eval zmesh_mode)" full
uci set zmesh.global.enabled=0; uci commit zmesh
is "mesh off, FTTR master: mode mgmt" "$(init_eval zmesh_mode)" mgmt
uci set zte_fttr.global.enabled=0; uci commit zte_fttr
is "mesh off, no FTTR: mode off" "$(init_eval zmesh_mode)" off
uci set zmesh.roompon.require_fttr=0; uci commit zmesh
is "require_fttr 0: mode mgmt" "$(init_eval zmesh_mode)" mgmt
rm -f "$T/mark"
is "not built in: mode off" "$(init_eval zmesh_mode)" off
touch "$T/mark"
uci set zmesh.roompon.enabled=off; uci commit zmesh
is "enabled off: mode off" "$(init_eval zmesh_mode)" off
uci set zmesh.roompon.enabled=1
uci set zmesh.global.fttr_slave=1; uci commit zmesh
is "fttr_slave: mode off" "$(init_eval zmesh_mode)" off
uci delete zmesh.global.fttr_slave
uci set zmesh.roompon.sn='A"B\C'
uci add_list zmesh.roompon.master_cap=5
uci add_list zmesh.roompon.master_cap=46
uci commit zmesh
init_eval generate_roompon_conf
if python3 - "$T/run/roompon-conf.json" <<'EOP'
import json, sys
c = json.load(open(sys.argv[1]))
assert c["sn"] == 'A"B\\C', c
assert c["master_cap"] == ["5", "46"], c
assert c["enabled"] == "1" and c["require_fttr"] == "0", c
assert "cfg_rev" not in c
EOP
then ok "roompon-conf.json: valid JSON, strings and lists"; else bad "roompon-conf.json"; fi
mode=$(stat -c %a "$T/run/roompon-conf.json" 2>/dev/null)
is "roompon-conf.json mode 600" "$mode" 600
uci set zmesh.roompon.enabled=0; uci commit zmesh
init_eval generate_roompon_conf
[ -e "$T/run/roompon-conf.json" ] && bad "off: file removed" || ok "off: file removed"
uci set zmesh.roompon.enabled=1; uci commit zmesh
sig1=$(init_eval 'config_load() { :; }; config_get() { eval "$1=\$4"; }; config_list_foreach() { :; }; cli_signature')
uci set zmesh.roompon.debug=2; uci commit zmesh
sig2=$(init_eval 'config_load() { :; }; config_get() { eval "$1=\$4"; }; config_list_foreach() { :; }; cli_signature')
is "roompon options are not in the restart signature" "$sig1" "$sig2"

# 7. reload with nothing to run: with RoomPON built in the service stays
# registered (start, no instance) so its zte_fttr trigger still fires;
# without it, stop as before
RL='config_load() { :; }; start() { echo start; }; stop() { echo stop; }; reload_service'
uci set zmesh.global.enabled=0
uci set zmesh.roompon.require_fttr=1; uci commit zmesh
uci set zte_fttr.global.enabled=0; uci commit zte_fttr
is "mode off, RoomPON built in: reload starts (no instance)" "$(init_eval "$RL")" start
rm -f "$T/mark"
is "mode off, no RoomPON: reload stops" "$(init_eval "$RL")" stop
touch "$T/mark"

rm -rf "$T"
echo "$fails failure(s)"
[ "$fails" -eq 0 ]
