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

# Start zmeshd the way start_service does (secrets of 2.4G on argv as today)
status_of() {
	local ssid psk enc i
	config_get ssid global ssid 'ZMesh'
	config_get psk global passphrase ''
	config_get enc global encryption 'sae-mixed'
	rm -f "$T/s.sock"
	"$ZMESHD" --sock "$T/s.sock" --config "$CONF_JSON" --bridge lo \
		--role controller --ssid "$ssid" --encryption "$enc" \
		${psk:+--psk "$psk"} --mod-dir "$MOD_DIR" \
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
# The JSON carries the options as set: no frozen copy of the 2.4G key
grep -q '"passphrase_5g": ""' "$CONF_JSON" && grep -q '"ssid_5g": ""' "$CONF_JSON" &&
	! grep -q '"passphrase_[56]g": "pass-2g-1234"' "$CONF_JSON" &&
	ok "blank 5G options stay blank in the JSON" || bad "JSON: $(cat "$CONF_JSON")"
[ "$(printf "%s\n" "$s" | json_field ssid_6g)" = "Home-Net-5G" ] &&
	ok "no ssid_5gh: 6G runs the 5G SSID" || bad "6G fallback: $s"

# 3b. Own third band (ssid_5gh): 6G values; a stale key_5gh without
#     ssid_5gh is not used
uci set zmesh.global.ssid_5gh='Home-Net-6'
uci set zmesh.global.key_5gh='pass-6g-9012'
uci commit zmesh
generate_json_config
grep -q '"ssid_6g": "Home-Net-6"' "$CONF_JSON" &&
grep -q '"passphrase_6g": "pass-6g-9012"' "$CONF_JSON" &&
	ok "init writes the 6G values" || bad "6G JSON: $(cat "$CONF_JSON")"
s=$(status_of)
[ "$(printf "%s\n" "$s" | json_field ssid_6g)" = "Home-Net-6" ] &&
	ok "zmeshd 6G=Home-Net-6" || bad "6G status: $s"
uci -q delete zmesh.global.ssid_5gh
uci commit zmesh
generate_json_config
grep -q '"passphrase_6g": ""' "$CONF_JSON" &&
	ok "key_5gh without ssid_5gh ignored" || bad "stale key_5gh: $(cat "$CONF_JSON")"
uci -q delete zmesh.global.key_5gh
uci commit zmesh

# 4. Option absent from the config: off as well
uci -q delete zmesh.global.smart_connect
uci commit zmesh
generate_json_config
grep -q '"ssid_5g"' "$CONF_JSON" && ok "smart_connect unset -> per-band" ||
	bad "smart_connect unset: $(cat "$CONF_JSON")"

# 5. Dual-band unification on: no 5G values, zmeshd sends one SSID
uci set zmesh.global.smart_connect='1'
uci commit zmesh
generate_json_config
if grep -qE '"(ssid|passphrase|encryption)_5g"' "$CONF_JSON"; then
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
	--psk pass-2g-1234 --mod-dir "$MOD_DIR" \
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
config_list_foreach() { :; }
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
uci set zmesh.global.ssid_5gh='Home-Net-6G'
uci commit zmesh
[ "$(cli_signature | md5sum)" != "$(cat "$CLI_SIG")" ] &&
	ok "cli signature: 6G change -> restart" || bad "cli signature missed ssid_5gh"
write_cli_signature
uci set zmesh.global.passphrase='pass-2g-9999'
uci commit zmesh
[ "$(cli_signature | md5sum)" != "$(cat "$CLI_SIG")" ] &&
	ok "cli signature: passphrase change -> restart" || bad "cli signature missed --psk"
[ "$(stat -c %a "$CLI_SIG")" = "600" ] && ok "cli signature file 600" ||
	bad "cli signature mode $(stat -c %a "$CLI_SIG")"

# 10. Keys hostapd would refuse: Mesh does not start / reload with them
logger() { echo "logger: $*" >> "$T/logger.log"; }
for k in 12345678 0123456789012345678901234567890123456789012345678901234567890ab \
	 0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef; do
	wifi_key_ok "$k" || bad "wifi_key_ok refused '$k'"
done
for k in 1234567 0123456789012345678901234567890123456789012345678901234567890abcd \
	 0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdeg; do
	wifi_key_ok "$k" && bad "wifi_key_ok took '$k'"
done
ok "wifi_key_ok: 8..63 characters or 64 hex digits"
fresh_config
uci set zmesh.global.ssid='Home-Net'
uci set zmesh.global.passphrase='pass-2g-1234'
uci set zmesh.global.smart_connect='0'
uci commit zmesh
check_wifi_keys && ok "valid profile passes" || bad "valid profile refused"
uci set zmesh.global.key_5g='short'
uci commit zmesh
check_wifi_keys && bad "short key_5g passed" || ok "short key_5g refused"
grep -q '5G Wi-Fi key' "$T/logger.log" && ok "refusal logged" || bad "no log line"
uci set zmesh.global.smart_connect='1'
uci commit zmesh
check_wifi_keys && ok "unified: key_5g not used, not checked" || bad "unified refused on key_5g"
uci set zmesh.global.smart_connect='0'
uci set zmesh.global.key_5g='pass-5g-5678'
uci set zmesh.global.ssid_5gh='Home-Net-6'
uci set zmesh.global.key_5gh='abc'
uci commit zmesh
check_wifi_keys && bad "short key_5gh passed" || ok "short key_5gh refused"
uci -q delete zmesh.global.ssid_5gh
uci commit zmesh
check_wifi_keys && ok "key_5gh without ssid_5gh not used" || bad "stale key_5gh refused"
uci set zmesh.global.passphrase='abc'
uci set zmesh.global.encryption='none'
uci commit zmesh
check_wifi_keys && ok "encryption none: key not checked" || bad "open profile refused"
uci set zmesh.global.passphrase=''
uci set zmesh.global.encryption='sae-mixed'
uci -q delete zmesh.global.key_5g
uci commit zmesh
check_wifi_keys && ok "blank key (untouched profile) left alone" || bad "blank key refused"

# 11. reload_service hot path: this unit's Wi-Fi synced before zmeshd
#     re-reads the JSON; a sync that changed a restart option restarts
fresh_config
uci set zmesh.global.ssid='Home-Net'
uci set zmesh.global.passphrase='pass-2g-1234'
uci commit zmesh
python3 -c "import socket,sys; socket.socket(socket.AF_UNIX).bind(sys.argv[1])" "$T/fake.sock"
SOCK_PATH=$T/fake.sock
cat > "$T/sync" <<EOS
#!/bin/sh
echo sync >> "$T/order"
[ -f "$T/sync-import" ] && uci set zmesh.global.ssid='Imported' && uci commit zmesh
exit 0
EOS
chmod +x "$T/sync"
SYNC_WIFI=$T/sync
procd_running() { return 0; }
procd_send_signal() { echo "hup $(sed -n 's/.*"ssid": "\([^"]*\)".*/\1/p' "$CONF_JSON" | head -1)" >> "$T/order"; }
start() { echo start >> "$T/order"; }
write_cli_signature
rm -f "$T/order"
reload_service
[ "$(tr '\n' ' ' < "$T/order")" = "sync hup Home-Net " ] &&
	ok "reload: sync-local-wifi before SIGHUP" || bad "reload order: $(cat "$T/order")"
touch "$T/sync-import"
rm -f "$T/order"
reload_service
[ "$(tr '\n' ' ' < "$T/order")" = "sync start " ] &&
	ok "reload: profile imported by the sync -> restart" || bad "reload after import: $(cat "$T/order")"
rm -f "$T/sync-import"

[ "$fail" -eq 0 ] && echo "test_band_creds: all passed" || echo "test_band_creds: $fail failure(s)"
exit "$fail"
