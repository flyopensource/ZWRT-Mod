#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
#
# Per-band fronthaul plumbing: 90-zmesh-migrate -> /etc/config/zmesh ->
# zmeshd.init (generate_json_config) -> zmeshd --config -> zmesh.status.
#
# usage: tests/test_band_creds.sh <zmeshd> <zmesh-ctl> <uci> [mod-dir]
#   <uci> is a host build of the uci CLI. zmeshd runs with --bridge lo; run
#   the script inside "unshare -rn" so it sends nothing on a real network.
set -u

HERE=$(cd "$(dirname "$0")/.." && pwd)
ZMESHD=$1
CTL=$2
UCI_BIN=$3
MOD_DIR=${4:-/nonexistent}
T=$(mktemp -d)
PID=
fail=0

cleanup() {
	[ -n "$PID" ] && kill "$PID" 2>/dev/null
	rm -rf "$T"
}
trap cleanup EXIT

ok() { echo "ok    $*"; }
bad() { echo "FAIL  $*"; fail=$((fail + 1)); }

mkdir -p "$T/etc/config" "$T/bin" "$T/run" "$T/uci-delta"
# uci on the sandbox config dir, for the scripts under test
cat > "$T/bin/uci" <<EOF
#!/bin/sh
exec "$UCI_BIN" -c "$T/etc/config" -t "$T/uci-delta" "\$@"
EOF
chmod +x "$T/bin/uci"
PATH="$T/bin:$PATH"
export PATH

# Stand-ins for /lib/functions.sh, reading the sandbox through uci
config_load() { :; }
config_list_foreach() {
	local __cl
	for __cl in $(uci -q get "zmesh.$1.$2"); do
		"$3" "$__cl"
	done
}
config_get() {
	local __cg
	__cg=$(uci -q get "zmesh.$2.$3")
	eval "$1=\${__cg:-\$4}"
}
config_get_bool() {
	local __cb
	config_get __cb "$2" "$3" "$4"
	case "$__cb" in
	1|on|true|yes|enabled) __cb=1 ;;
	0|off|false|no|disabled) __cb=0 ;;
	*) __cb=$4 ;;
	esac
	eval "$1=\$__cb"
}

# 90-zmesh-migrate on the sandbox paths
sed "s#/etc/config/#$T/etc/config/#g" "$HERE/files/90-zmesh-migrate" > "$T/migrate"
migrate() { sh "$T/migrate"; }

# shellcheck source=../files/zmeshd.init
. "$HERE/files/zmeshd.init"
RUN_DIR=$T/run
CONF_JSON=$T/run/zmeshd.json

# Start zmeshd the way start_service does: the passphrase only in the JSON
status_of() {
	local ssid enc i
	config_get ssid global ssid 'ZMesh'
	config_get enc global encryption 'sae-mixed'
	rm -f "$T/s.sock"
	"$ZMESHD" --sock "$T/s.sock" --config "$CONF_JSON" --bridge lo \
		--role controller --ssid "$ssid" --encryption "$enc" \
		--mod-dir "$MOD_DIR" \
		--profile-dir "$HERE/src/profiles" >"$T/zmeshd.log" 2>&1 &
	PID=$!
	i=0
	while [ ! -S "$T/s.sock" ] && [ $i -lt 50 ]; do
		sleep 0.1
		i=$((i + 1))
	done
	"$CTL" --sock "$T/s.sock" status
	kill "$PID" 2>/dev/null
	wait "$PID" 2>/dev/null
	PID=
}

json_field() {
	sed -n "s/.*\"$1\":\"\\([^\"]*\\)\".*/\\1/p"
}

fresh_config() {
	cp "$HERE/files/zmesh.config" "$T/etc/config/zmesh"
	rm -f "$T/etc/config/zte_mesh"
}

# 1. Legacy zte_mesh profile with its own 5G name/key survives the migration
fresh_config
cat > "$T/etc/config/zte_mesh" <<'EOF'
config mesh 'global'
	option enabled '1'
	option role 'controller'
	option ssid 'Home-Net'
	option key 'pass-2g-1234'
	option encryption 'sae-mixed'
	option smart_connect '0'
	option ssid_5g 'Home-Net_5G'
	option key_5g 'pass-5g-5678'
	option encryption_5g 'sae'
EOF
migrate
[ "$(uci -q get zmesh.global.ssid_5g)" = "Home-Net_5G" ] &&
[ "$(uci -q get zmesh.global.key_5g)" = "pass-5g-5678" ] &&
[ "$(uci -q get zmesh.global.ssid)" = "Home-Net" ] &&
[ "$(uci -q get zmesh.global.smart_connect)" = "0" ] &&
	ok "migrate keeps distinct 2.4G/5G names" || bad "migrate: $(uci -q show zmesh.global | grep -E 'ssid|key|smart')"

generate_json_config
[ "$(stat -c %a "$CONF_JSON")" = "600" ] && ok "config JSON mode 600" ||
	bad "config JSON mode $(stat -c %a "$CONF_JSON")"
grep -q '"ssid_5g": "Home-Net_5G"' "$CONF_JSON" &&
grep -q '"passphrase_5g": "pass-5g-5678"' "$CONF_JSON" &&
grep -q '"encryption_5g": "sae"' "$CONF_JSON" &&
	ok "init writes the 5G values" || bad "init JSON: $(cat "$CONF_JSON")"
grep -q '"passphrase": "pass-2g-1234"' "$CONF_JSON" &&
	ok "init writes the 2.4G passphrase" || bad "init JSON passphrase: $(cat "$CONF_JSON")"
s=$(status_of)
[ "$(printf "%s\n" "$s" | json_field ssid)" = "Home-Net" ] &&
[ "$(printf "%s\n" "$s" | json_field ssid_5g)" = "Home-Net_5G" ] &&
	ok "zmeshd 2.4G=Home-Net 5G=Home-Net_5G" || bad "zmeshd status: $s"

# 2. Legacy profile without smart_connect: package default (off) stays
fresh_config
cat > "$T/etc/config/zte_mesh" <<'EOF'
config mesh 'global'
	option enabled '1'
	option role 'controller'
	option ssid 'Home-Net'
	option key 'pass-2g-1234'
EOF
migrate
[ "$(uci -q get zmesh.global.smart_connect)" = "0" ] &&
	ok "migrate without legacy smart_connect: unification off" ||
	bad "smart_connect=$(uci -q get zmesh.global.smart_connect)"

# 3. Unification off, no ssid_5g: same rule as sync-local-wifi (ssid + suffix)
generate_json_config
s=$(status_of)
[ "$(printf "%s\n" "$s" | json_field ssid_5g)" = "Home-Net-5G" ] &&
	ok "empty ssid_5g -> ssid + essid_suffix" || bad "fallback: $s"

# 4. Option absent from the config: off as well
uci -q delete zmesh.global.smart_connect
uci commit zmesh
generate_json_config
grep -q '"ssid_5g": "Home-Net-5G"' "$CONF_JSON" && ok "smart_connect unset -> per-band" ||
	bad "smart_connect unset: $(cat "$CONF_JSON")"

# 5. Dual-band unification on: 5G values empty, zmeshd sends one SSID
uci set zmesh.global.smart_connect='1'
uci commit zmesh
generate_json_config
if grep -qE '"(ssid|passphrase|encryption)_5gh?": "[^"]' "$CONF_JSON"; then
	bad "unified JSON has 5G values: $(cat "$CONF_JSON")"
else
	ok "unified: JSON without 5G values"
fi
s=$(status_of)
[ "$(printf "%s\n" "$s" | json_field ssid_5g)" = "Home-Net" ] &&
	ok "unified: zmeshd 5G=2.4G name" || bad "unified status: $s"

# 6. Same values in both bands: zmeshd treats it as unified
uci set zmesh.global.smart_connect='0'
uci set zmesh.global.ssid_5g='Home-Net'
uci set zmesh.global.key_5g='pass-2g-1234'
uci commit zmesh
generate_json_config
s=$(status_of)
[ "$(printf "%s\n" "$s" | json_field ssid_5g)" = "Home-Net" ] && ok "equal 5G values" ||
	bad "equal values: $s"

# 7. Quotes and backslashes survive the JSON round trip
uci set zmesh.global.ssid_5g='Ho"me\5G'
uci commit zmesh
generate_json_config
s=$(status_of)
printf "%s\n" "$s" | grep -q '"ssid_5g":"Ho\\"me\\\\5G"' && ok "escaped 5G SSID" ||
	bad "escaping: $s"

# 8. Hot reload (SIGHUP, as reload_service does): new 5G values, then
#    unification on, without a restart
uci set zmesh.global.ssid_5g='Home-Net_5G'
uci set zmesh.global.key_5g='pass-5g-5678'
uci commit zmesh
generate_json_config
rm -f "$T/s.sock"
"$ZMESHD" --sock "$T/s.sock" --config "$CONF_JSON" --bridge lo \
	--role controller --ssid Home-Net --encryption sae-mixed \
	--mod-dir "$MOD_DIR" \
	--profile-dir "$HERE/src/profiles" >"$T/zmeshd-hup.log" 2>&1 &
PID=$!
i=0
while [ ! -S "$T/s.sock" ] && [ $i -lt 50 ]; do sleep 0.1; i=$((i + 1)); done
hup_status() {
	kill -HUP "$PID"
	sleep 1.5
	"$CTL" --sock "$T/s.sock" status | json_field ssid_5g
}
uci set zmesh.global.ssid_5g='Home-Net-Other'
uci commit zmesh
generate_json_config
[ "$(hup_status)" = "Home-Net-Other" ] && ok "SIGHUP: new ssid_5g" ||
	bad "SIGHUP ssid_5g: $(cat "$T/zmeshd-hup.log" | tail -3)"
uci set zmesh.global.smart_connect='1'
uci commit zmesh
generate_json_config
[ "$(hup_status)" = "Home-Net" ] && ok "SIGHUP: unification on -> one SSID" ||
	bad "SIGHUP unified"
kill "$PID" 2>/dev/null
wait "$PID" 2>/dev/null
PID=

# 9. reload_service: a roaming-only change hot reloads; the Wi-Fi profile
#    (2.4G or 5G) restarts, so agents get the Renew
CLI_SIG=$T/run/zmeshd.cli
write_cli_signature
uci set zmesh.global.roam_hysteresis='10'
uci commit zmesh
[ "$(cli_signature | md5sum)" = "$(cat "$CLI_SIG")" ] &&
	ok "cli signature: roaming change -> hot reload" || bad "cli signature moved on a roaming change"
uci set zmesh.global.ssid_5g='Home-Net-Third'
uci commit zmesh
[ "$(cli_signature | md5sum)" != "$(cat "$CLI_SIG")" ] &&
	ok "cli signature: 5G change -> restart" || bad "cli signature missed ssid_5g"
write_cli_signature
uci set zmesh.global.passphrase='pass-2g-9999'
uci commit zmesh
[ "$(cli_signature | md5sum)" != "$(cat "$CLI_SIG")" ] &&
	ok "cli signature: passphrase change -> restart" || bad "cli signature missed --psk"
[ "$(stat -c %a "$CLI_SIG")" = "600" ] && ok "cli signature file 600" ||
	bad "cli signature mode $(stat -c %a "$CLI_SIG")"

# 10. Fronthaul for stock ZTE agents: defaults, then every key set
fresh_config
generate_json_config
grep -q '"zte_acd": 0,' "$CONF_JSON" && grep -q '"hidden": 0,' "$CONF_JSON" &&
grep -q '"guest_ssid": ""' "$CONF_JSON" && grep -q '"iot_ssid": ""' "$CONF_JSON" &&
grep -q '"acl_mode": "disabled"' "$CONF_JSON" && grep -q '"acl_macs": \[\]' "$CONF_JSON" &&
	ok "fronthaul defaults: zte_acd off, no Guest/IoT, no ACL" ||
	bad "fronthaul defaults: $(cat "$CONF_JSON")"
write_cli_signature
uci set zmesh.global.zte_acd='1'
uci commit zmesh
[ "$(cli_signature | md5sum)" != "$(cat "$CLI_SIG")" ] &&
	ok "cli signature: zte_acd -> restart" || bad "cli signature missed zte_acd"
write_cli_signature
uci set zmesh.global.guest_enabled='1'
uci set zmesh.global.guest_ssid=' Home "Guest" '
uci set zmesh.global.guest_key='guest-pass-1'
uci commit zmesh
[ "$(cli_signature | md5sum)" != "$(cat "$CLI_SIG")" ] &&
	ok "cli signature: Guest -> restart" || bad "cli signature missed Guest"
write_cli_signature
uci set zmesh.global.hidden='1'
uci commit zmesh
[ "$(cli_signature | md5sum)" != "$(cat "$CLI_SIG")" ] &&
	ok "cli signature: hidden -> restart" || bad "cli signature missed hidden"
write_cli_signature
uci add_list zmesh.global.acl_mac='02:00:00:00:00:01'
uci commit zmesh
[ "$(cli_signature | md5sum)" != "$(cat "$CLI_SIG")" ] &&
	ok "cli signature: acl_mac -> restart" || bad "cli signature missed acl_mac"
uci set zmesh.global.iot_enabled='1'
uci set zmesh.global.iot_ssid='Home-IoT'
uci set zmesh.global.acl_mode='deny'
uci add_list zmesh.global.acl_mac='not-a-mac'
uci add_list zmesh.global.acl_mac='02:00:00:00:00:02'
uci commit zmesh
generate_json_config
grep -q '"zte_acd": 1,' "$CONF_JSON" && grep -q '"hidden": 1,' "$CONF_JSON" &&
grep -qF '"guest_ssid": "Home \"Guest\""' "$CONF_JSON" &&
grep -q '"guest_key": "guest-pass-1"' "$CONF_JSON" &&
grep -q '"iot_ssid": "Home-IoT"' "$CONF_JSON" &&
grep -q '"acl_mode": "deny"' "$CONF_JSON" &&
grep -q '"acl_macs": \["02:00:00:00:00:01", "02:00:00:00:00:02"\]' "$CONF_JSON" &&
	ok "init writes Guest, IoT, hidden, ACL and zte_acd" ||
	bad "fronthaul JSON: $(cat "$CONF_JSON")"
if command -v python3 >/dev/null 2>&1; then
	python3 -c 'import json, sys; json.load(open(sys.argv[1]))' "$CONF_JSON" 2>/dev/null &&
		ok "config JSON parses" || bad "config JSON does not parse"
fi

[ "$fail" -eq 0 ] && echo "test_band_creds: all passed" || echo "test_band_creds: $fail failure(s)"
exit "$fail"
