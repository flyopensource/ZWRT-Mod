#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
#
# Host test for target/linux/zte/base-files/etc/rc.button/rfkill (WLAN key)
# together with the real zmesh sync-local-wifi.
#
#   UCI=/path/to/host/uci UCODE=/path/to/ucode [UCODE_LIB=dir] [LIBDIR=dir] \
#       sh target/linux/zte/tests/test_rc_button_rfkill.sh
#
# UCI is the uci command line tool, UCODE a host ucode with the uci and fs
# modules (UCODE_LIB: its module dir, LIBDIR: LD_LIBRARY_PATH for both).
# Configs live in a scratch dir (uci -c / ZMESH_UCI_CONFDIR); wifi and
# logger are stubs. The bridge is "lo", so the unit's MAC is all zeroes.

set -u

HERE="$(cd "$(dirname "$0")" && pwd)"
TOP="$(cd "$HERE/../../../.." && pwd)"
BTN="$TOP/target/linux/zte/base-files/etc/rc.button/rfkill"
SYNC="$TOP/package/fxfall/zmesh/zmesh/files/sync-local-wifi.uc"
UCI="${UCI:-uci}"
UCODE="${UCODE:-ucode}"
UCODE_LIB="${UCODE_LIB:-}"
LIBDIR="${LIBDIR:-}"
T="$(mktemp -d)"
trap 'rm -rf "$T"' EXIT
fails=0
C="$T/config"
mkdir -p "$T/bin" "$C"

cat > "$T/bin/uci" <<EOF
#!/bin/sh
LD_LIBRARY_PATH="$LIBDIR" exec "$UCI" "\$@"
EOF
cat > "$T/bin/wifi" <<EOF
#!/bin/sh
echo "wifi \$*" >> "$T/calls"
EOF
cat > "$T/bin/logger" <<EOF
#!/bin/sh
echo "logger \$*" >> "$T/calls"
EOF
chmod +x "$T/bin/uci" "$T/bin/wifi" "$T/bin/logger"
PATH="$T/bin:$PATH"
export PATH

check() {
	if [ "$3" = "$4" ]; then
		echo "ok   $1: $2 = $3"
	else
		echo "FAIL $1: $2 = '$3', want '$4'"
		fails=$((fails + 1))
	fi
}

get() {
	uci -c "$C" -q get "$1" || echo "<unset>"
}

# press [ACTION] [TYPE]: run the key handler
press() {
	ACTION="${1:-released}" TYPE="${2:-}" BUTTON=rfkill SEEN=0 \
		ZTE_RFKILL_CONFDIR="$C" sh "$BTN"
}

sync_wifi() {
	ZMESH_UCI_CONFDIR="$C" ZMESH_DRY_RUN=1 LD_LIBRARY_PATH="$LIBDIR" \
		"$UCODE" ${UCODE_LIB:+-L "$UCODE_LIB"} "$SYNC" "$@" >/dev/null 2>&1
}

wireless() {
	cat > "$C/wireless" <<EOF
config wifi-device 'radio0'
	option type 'mac80211'
	option band '2g'
	option channel '1'
	option disabled '${1:-0}'
${3:-}
config wifi-device 'radio1'
	option type 'mac80211'
	option band '5g'
	option channel '36'
	option disabled '${2:-0}'
${4:-}
config wifi-iface 'default_radio0'
	option device 'radio0'
	option network 'lan'
	option mode 'ap'
	option ssid 'home'
	option encryption 'psk2'
	option key 'homekey123'

config wifi-iface 'default_radio1'
	option device 'radio1'
	option network 'lan'
	option mode 'ap'
	option ssid 'home-5G'
	option encryption 'psk2'
	option key 'homekey123'
EOF
}

# zmesh <enabled> <role> <node id> [extra global lines]
zmesh() {
	cat > "$C/zmesh" <<EOF
config zmesh 'global'
	option enabled '$1'
	option role '$2'
	option bridge 'lo'
	option ssid 'MeshNet'
	option passphrase 'meshkey123'
	option encryption 'psk2'
	option roam_11r '0'
	option user_disabled '1'

config node 'n1'
	option node_id '$3'
	option band_2g_disabled '0'
	option band_5g_disabled '0'
	option band_2g_channel '6'
EOF
}

zte_mesh() {
	printf "config zte_mesh 'global'\n\toption user_disabled '1'\n" > "$C/zte_mesh"
}

sh -n "$BTN" && echo "ok   sh -n rfkill" || { echo "FAIL sh -n rfkill"; fails=$((fails + 1)); }

[ -r /sys/class/net/lo/address ] || { echo "FAIL no /sys/class/net/lo/address"; exit 1; }

# --- 1. no zmesh: plain toggle, as base-files
rm -f "$C/zmesh" "$T/calls"
wireless 0 0
press pressed
check nozmesh-pressed radio0.disabled "$(get wireless.radio0.disabled)" 0
press
check nozmesh-off radio0.disabled "$(get wireless.radio0.disabled)" 1
check nozmesh-off radio1.disabled "$(get wireless.radio1.disabled)" 1
check nozmesh-off "wifi up called" "$(grep -c '^wifi up$' "$T/calls")" 1
press
check nozmesh-on radio0.disabled "$(get wireless.radio0.disabled)" 0
check nozmesh-on radio1.disabled "$(get wireless.radio1.disabled)" 0
# one radio on: any on -> all off
wireless 1 0
press
check nozmesh-mixed radio0.disabled "$(get wireless.radio0.disabled)" 1
check nozmesh-mixed radio1.disabled "$(get wireless.radio1.disabled)" 1

# --- 2. slide switch
wireless 0 0
press released switch
check switch-released radio0.disabled "$(get wireless.radio0.disabled)" 1
press pressed switch
check switch-pressed radio0.disabled "$(get wireless.radio0.disabled)" 0

# --- 3. the fight without this handler: device off, override '0', sync -> on again
wireless 1 1
zmesh 1 controller 00:00:00:00:00:00
sync_wifi
check baseline-fight radio0.disabled "$(get wireless.radio0.disabled)" 0

# --- 4. controller with a local override: key off survives sync, --force, restart
wireless 0 0
zmesh 1 controller 00:00:00:00:00:00
zte_mesh
sync_wifi
press
check ctl-off radio0.disabled "$(get wireless.radio0.disabled)" 1
check ctl-off radio1.disabled "$(get wireless.radio1.disabled)" 1
check ctl-off n1.band_2g_disabled "$(get zmesh.n1.band_2g_disabled)" 1
check ctl-off n1.band_5g_disabled "$(get zmesh.n1.band_5g_disabled)" 1
check ctl-off n1.band_2g_channel "$(get zmesh.n1.band_2g_channel)" 6
sync_wifi
check ctl-off-sync radio0.disabled "$(get wireless.radio0.disabled)" 1
check ctl-off-sync radio1.disabled "$(get wireless.radio1.disabled)" 1
check ctl-off-sync default_radio0.ssid "$(get wireless.default_radio0.ssid)" MeshNet
sync_wifi --force
check ctl-off-force radio0.disabled "$(get wireless.radio0.disabled)" 1
press
check ctl-on radio0.disabled "$(get wireless.radio0.disabled)" 0
check ctl-on n1.band_5g_disabled "$(get zmesh.n1.band_5g_disabled)" 0
sync_wifi
check ctl-on-sync radio1.disabled "$(get wireless.radio1.disabled)" 0
check user_disabled zmesh "$(get zmesh.global.user_disabled)" 1
check user_disabled zte_mesh "$(get zte_mesh.global.user_disabled)" 1

# --- 5. restore marker: key choice kept when Mesh goes off
wireless 0 0 "	option zmesh_orig_disabled '0'"
zmesh 1 controller 00:00:00:00:00:00
press
check marker-off radio0.zmesh_orig_disabled "$(get wireless.radio0.zmesh_orig_disabled)" 1
check marker-off radio1.zmesh_orig_disabled "$(get wireless.radio1.zmesh_orig_disabled)" "<unset>"
uci -c "$C" set zmesh.global.enabled=0
uci -c "$C" commit zmesh
sync_wifi --restore
check marker-restore radio0.disabled "$(get wireless.radio0.disabled)" 1
check marker-restore radio0.zmesh_orig_disabled "$(get wireless.radio0.zmesh_orig_disabled)" "<unset>"
check marker-restore radio1.disabled "$(get wireless.radio1.disabled)" 1
# marker saved as __unset__ (option was absent before the takeover)
wireless 0 0 "	option zmesh_orig_disabled '__unset__'"
zmesh 1 controller 00:00:00:00:00:00
press
check marker-unset radio0.zmesh_orig_disabled "$(get wireless.radio0.zmesh_orig_disabled)" 1

# --- 6. override of another node is not touched
wireless 0 0
zmesh 1 controller AA:BB:CC:00:11:22
press
check other-node radio0.disabled "$(get wireless.radio0.disabled)" 1
check other-node n1.band_2g_disabled "$(get zmesh.n1.band_2g_disabled)" 0

# --- 7. node_id with blanks around it still matches (sync-local-wifi trims)
wireless 0 0
zmesh 1 controller 00:00:00:00:00:00
sed -i "s/option node_id .*/option node_id ' 00:00:00:00:00:00 '/" "$C/zmesh"
press
check trim-node n1.band_2g_disabled "$(get zmesh.n1.band_2g_disabled)" 1

# --- 8. agent: Wi-Fi belongs to zmesh-agent, sync-local-wifi leaves it
wireless 0 0
zmesh 1 agent 02:00:00:00:00:99
zte_mesh
press
check agent-off radio0.disabled "$(get wireless.radio0.disabled)" 1
sync_wifi
check agent-off-sync radio0.disabled "$(get wireless.radio0.disabled)" 1
sync_wifi --restore
check agent-off-restore radio1.disabled "$(get wireless.radio1.disabled)" 1
check agent user_disabled "$(get zmesh.global.user_disabled)" 1
check agent zte_mesh.user_disabled "$(get zte_mesh.global.user_disabled)" 1

# --- 9. no wifi-device: nothing written, no reload
rm -f "$T/calls"
: > "$C/wireless"
press
check no-radio "wifi calls" "$(cat "$T/calls" 2>/dev/null | grep -c wifi)" 0

# --- 10. key paths never touch user_disabled
for f in "$BTN" \
	 "$TOP/package/network/config/wifi-scripts/files/etc/rc.button/wps" \
	 "$TOP/package/network/config/wifi-scripts/files/etc/rc.wps/40-wps_ap" \
	 "$TOP/package/network/config/wifi-scripts/files/etc/rc.wps/50-wps_sta" \
	 "$TOP/package/fxfall/zmesh/zmesh/files/50-zmesh-wps"; do
	if [ ! -f "$f" ]; then
		echo "FAIL missing $f"; fails=$((fails + 1))
	elif grep -q user_disabled "$f"; then
		echo "FAIL $f mentions user_disabled"; fails=$((fails + 1))
	else
		echo "ok   no user_disabled in ${f#$TOP/}"
	fi
done

echo "fails=$fails"
[ "$fails" -eq 0 ]
