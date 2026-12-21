#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
#
# Host test for sync-local-wifi --legacy-cleanup (zte-meshd -> zmesh
# migration on an agent / FTTR slave) and the later --restore.
#
#   UCODE=/path/to/ucode [UCODE_LIB=/path/to/lib] sh tests/test_sync_local_wifi_legacy.sh
#
# Needs a host ucode with the uci and fs modules. The script reads
# /etc/config through uci's default path, so each case runs in a private
# user + mount namespace (unshare -rm) with a scratch copy of /etc bound
# over /etc. Nothing outside the scratch directory is written.

set -eu

HERE="$(cd "$(dirname "$0")" && pwd)"
SCRIPT="$HERE/../files/sync-local-wifi.uc"
UCODE="${UCODE:-ucode}"
UCODE_LIB="${UCODE_LIB:-}"
export UCODE UCODE_LIB
T="$(mktemp -d)"
trap 'rm -rf "$T"' EXIT
fails=0

# run_case <name> <zmesh role> <wireless file> -- sync-local-wifi args
run_case() {
	name="$1"; role="$2"; wl="$3"; shift 4
	rm -rf "$T/etc"
	mkdir -p "$T/etc"
	cp -a /etc/. "$T/etc/" 2>/dev/null || true
	mkdir -p "$T/etc/config"
	cp "$wl" "$T/etc/config/wireless"
	printf "config zmesh 'global'\n\toption enabled '%s'\n\toption role '%s'\n" \
		"${ZM_ENABLED:-1}" "$role" > "$T/etc/config/zmesh"
	unshare -rm sh -c '
		mount --bind "$1/etc" /etc || exit 90
		shift
		LD_LIBRARY_PATH="$UCODE_LIB" "$UCODE" "$@"
	' sh "$T" "$SCRIPT" "$@" || { echo "FAIL $name: script exit $?"; fails=$((fails + 1)); }
	cp "$T/etc/config/wireless" "$T/out.$name"
}

# opt <file> <section> <option>: value or <unset>
opt() {
	awk -v s="$2" -v o="$3" '
		$1 == "config" { gsub(/\047/, "", $3); cur = $3 }
		cur == s && $1 == "option" && $2 == o { v = $0; sub(/^[ \t]*option[ \t]+[^ \t]+[ \t]+/, "", v); gsub(/\047/, "", v); print v; f = 1; exit }
		END { if (!f) print "<unset>" }' "$1"
}

has_sec() {
	grep -q "^config wifi-iface '$2'" "$1"
}

check() {
	if [ "$3" = "$4" ]; then
		echo "ok   $1: $2 = $3"
	else
		echo "FAIL $1: $2 = '$3', want '$4'"
		fails=$((fails + 1))
	fi
}

# No enabled AP may be open
check_no_open() {
	n="$(awk '
		$1 == "config" { if (ap && dis != "1" && (enc == "" || enc == "none")) bad++; ap = ($2 == "wifi-iface"); dis = ""; enc = "" }
		$1 == "option" && $2 == "disabled" { dis = $3; gsub(/\047/, "", dis) }
		$1 == "option" && $2 == "encryption" { enc = $3; gsub(/\047/, "", enc) }
		END { if (ap && dis != "1" && (enc == "" || enc == "none")) bad++; print bad + 0 }' "$2")"
	check "$1" "open enabled APs" "$n" 0
}

radio() {
	printf "config wifi-device '%s'\n\toption type 'mac80211'\n\toption band '%s'\n\toption disabled '0'\n\n" "$1" "$2"
}

# Suspended user AP: <radio> <ssid> <encryption> [key]
user_ap() {
	printf "config wifi-iface 'default_%s'\n\toption device '%s'\n\toption network 'lan'\n\toption mode 'ap'\n\toption ssid '%s'\n\toption encryption '%s'\n" "$1" "$1" "$2" "$3"
	[ -n "${4:-}" ] && printf "\toption key '%s'\n" "$4"
	printf "\toption disabled '1'\n\toption zmesh_suspended '1'\n\n"
}

# zte-meshd managed AP: <radio> <ssid>
mesh_ap() {
	printf "config wifi-iface 'zmesh_ap_%s'\n\toption zmesh_managed '1'\n\toption device '%s'\n\toption network 'lan'\n\toption mode 'ap'\n\toption ssid '%s'\n\toption hidden '0'\n\toption encryption 'sae-mixed'\n\toption key 'meshkey123'\n\toption ieee80211r '1'\n\toption mobility_domain '1a2b'\n\toption ft_over_ds '0'\n\toption ieee80211k '1'\n\toption bss_transition '1'\n\n" "$1" "$1" "$2"
}

# A: open firmware-default user APs suspended under zte-meshd (AV5 slave shape)
{ radio radio0 2g; user_ap radio0 ZWRT-2G none; radio radio1 5g; user_ap radio1 ZWRT-5G none
  mesh_ap radio0 Mesh-Test; mesh_ap radio1 Mesh-Test_5G; } > "$T/wl.A"
run_case A agent "$T/wl.A" -- --legacy-cleanup --no-reload
o="$T/out.A"
check A "managed APs dropped" "$(has_sec "$o" zmesh_ap_radio0 && echo y || echo n)$(has_sec "$o" zmesh_ap_radio1 && echo y || echo n)" nn
check A "2G ssid" "$(opt "$o" default_radio0 ssid)" Mesh-Test
check A "5G ssid" "$(opt "$o" default_radio1 ssid)" Mesh-Test_5G
check A "2G encryption" "$(opt "$o" default_radio0 encryption)" sae-mixed
check A "5G key" "$(opt "$o" default_radio1 key)" meshkey123
check A "2G disabled" "$(opt "$o" default_radio0 disabled)" 0
check A "2G ft local" "$(opt "$o" default_radio0 ft_psk_generate_local)" 1
check A "2G suspended marker" "$(opt "$o" default_radio0 zmesh_suspended)" "<unset>"
check A "2G saved ssid" "$(opt "$o" default_radio0 zmesh_orig_ssid)" ZWRT-2G
check A "2G saved encryption" "$(opt "$o" default_radio0 zmesh_orig_encryption)" none
check A "2G saved key" "$(opt "$o" default_radio0 zmesh_orig_key)" __unset__
check_no_open A "$o"

# A2: the same unit later turned controller with Mesh off: user Wi-Fi back,
# but the open pre-mesh AP stays off
ZM_ENABLED=0
run_case A2 controller "$o" -- --restore --no-reload
unset ZM_ENABLED
o="$T/out.A2"
check A2 "2G ssid" "$(opt "$o" default_radio0 ssid)" ZWRT-2G
check A2 "2G encryption" "$(opt "$o" default_radio0 encryption)" none
check A2 "2G key" "$(opt "$o" default_radio0 key)" "<unset>"
check A2 "2G disabled (open pre-mesh AP stays off)" "$(opt "$o" default_radio0 disabled)" 1
check A2 "2G markers" "$(grep -c zmesh_orig_ "$o" || true)" 0
check_no_open A2 "$o"

# B: secured user APs (G100P slave shape): mesh names win over the defaults
{ radio radio0 2g; user_ap radio0 ZWRT-2G psk2 userkey99; radio radio1 5g; user_ap radio1 ZWRT-5G psk2 userkey99
  mesh_ap radio0 Mesh-Test; mesh_ap radio1 Mesh-Test_5G; } > "$T/wl.B"
run_case B agent "$T/wl.B" -- --legacy-cleanup --no-reload
o="$T/out.B"
check B "2G ssid" "$(opt "$o" default_radio0 ssid)" Mesh-Test
check B "5G ssid" "$(opt "$o" default_radio1 ssid)" Mesh-Test_5G
check B "5G saved key" "$(opt "$o" default_radio1 zmesh_orig_key)" userkey99
check B "secured AP no saved disabled" "$(opt "$o" default_radio1 zmesh_orig_disabled)" "<unset>"
check_no_open B "$o"

# C: no managed AP on a radio: an open suspended AP stays off, a secured one wakes
{ radio radio0 2g; user_ap radio0 ZWRT-2G none; radio radio1 5g; user_ap radio1 Own-5G psk2 userkey99; } > "$T/wl.C"
run_case C agent "$T/wl.C" -- --legacy-cleanup --no-reload
o="$T/out.C"
check C "open 2G disabled" "$(opt "$o" default_radio0 disabled)" 1
check C "open 2G suspended marker" "$(opt "$o" default_radio0 zmesh_suspended)" "<unset>"
check C "secured 5G disabled" "$(opt "$o" default_radio1 disabled)" 0
check C "secured 5G ssid" "$(opt "$o" default_radio1 ssid)" Own-5G
check_no_open C "$o"

if [ "$fails" -ne 0 ]; then
	echo "$fails check(s) FAILED"
	exit 1
fi
echo "all sync-local-wifi legacy-cleanup checks passed"
