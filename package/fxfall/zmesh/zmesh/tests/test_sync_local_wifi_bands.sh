#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
#
# Host test for the controller takeover in sync-local-wifi: per-band SSID /
# key / encryption of every radio (2.4G, 5G, second 5G, 6G) by the rule
# zmeshd applies to what it sends the agents, and keys that would turn into
# an open network.
#
#   UCODE=/path/to/ucode [UCODE_LIB=/path/to/lib] sh tests/test_sync_local_wifi_bands.sh
#
# Needs a host ucode with the uci and fs modules. The script runs on a
# scratch UCI directory (ZMESH_UCI_CONFDIR) and does not reload Wi-Fi
# (ZMESH_DRY_RUN=1).

set -eu

HERE="$(cd "$(dirname "$0")" && pwd)"
SCRIPT="$HERE/../files/sync-local-wifi.uc"
UCODE="${UCODE:-ucode}"
UCODE_LIB="${UCODE_LIB:-}"
T="$(mktemp -d)"
trap 'rm -rf "$T"' EXIT
fails=0

check() {
	if [ "$3" = "$4" ]; then
		echo "ok   $1: $2 = $3"
	else
		echo "FAIL $1: $2 = '$3', want '$4'"
		fails=$((fails + 1))
	fi
}

opt() {
	awk -v s="$2" -v o="$3" '
		$1 == "config" { gsub(/\047/, "", $3); cur = $3 }
		cur == s && $1 == "option" && $2 == o { v = $0; sub(/^[ \t]*option[ \t]+[^ \t]+[ \t]+/, "", v); gsub(/\047/, "", v); print v; f = 1; exit }
		END { if (!f) print "<unset>" }' "$1"
}

radio() {
	printf "config wifi-device '%s'\n\toption type 'mac80211'\n\toption band '%s'\n\n" "$1" "$2"
}

user_ap() {
	printf "config wifi-iface 'default_%s'\n\toption device '%s'\n\toption network 'lan'\n\toption mode 'ap'\n\toption ssid 'User-%s'\n\toption encryption 'psk2'\n\toption key 'userkey99'\n\n" "$1" "$1" "$1"
}

# 2.4G, 5G, second 5G, 6G
wireless() {
	radio radio0 2g; user_ap radio0
	radio radio1 5g; user_ap radio1
	radio radio2 5g; user_ap radio2
	radio radio3 6g; user_ap radio3
}

# run_case <name> <zmesh global options...>
run_case() {
	name="$1"; shift
	rm -rf "$T/c"
	mkdir -p "$T/c"
	wireless > "$T/c/wireless"
	{
		printf "config zmesh 'global'\n\toption enabled '1'\n\toption role 'controller'\n"
		printf "\toption onboard_state 'configured'\n\toption roam_11r '0'\n"
		for o in "$@"; do
			printf "\toption %s '%s'\n" "${o%%=*}" "${o#*=}"
		done
	} > "$T/c/zmesh"
	ZMESH_UCI_CONFDIR="$T/c" ZMESH_DRY_RUN=1 \
	ZMESH_FT_RUNTIME_JSON="$T/none" ZMESH_CLUSTER_STATE_JSON="$T/none" \
		LD_LIBRARY_PATH="$UCODE_LIB" "$UCODE" "$SCRIPT" ||
		{ echo "FAIL $name: script exit $?"; fails=$((fails + 1)); }
	cp "$T/c/wireless" "$T/out.$name"
}

# A: blank 5G options: every 5G radio and the 6G radio run ssid + suffix and
#    the 2.4G key (6G forced to SAE)
run_case A ssid=Home passphrase=pass-2g-1234 encryption=sae-mixed
o="$T/out.A"
check A "2G ssid" "$(opt "$o" default_radio0 ssid)" Home
check A "5G ssid" "$(opt "$o" default_radio1 ssid)" Home-5G
check A "second 5G ssid" "$(opt "$o" default_radio2 ssid)" Home-5G
check A "6G ssid" "$(opt "$o" default_radio3 ssid)" Home-5G
check A "6G key" "$(opt "$o" default_radio3 key)" pass-2g-1234
check A "6G encryption" "$(opt "$o" default_radio3 encryption)" sae

# B: own 5G and third band: second 5G and 6G take ssid_5gh, key falls back to 5G
run_case B ssid=Home passphrase=pass-2g-1234 ssid_5g=Home-5 key_5g=pass-5g-5678 \
	encryption_5g=psk2 ssid_5gh=Home-6
o="$T/out.B"
check B "5G ssid" "$(opt "$o" default_radio1 ssid)" Home-5
check B "5G key" "$(opt "$o" default_radio1 key)" pass-5g-5678
check B "second 5G ssid" "$(opt "$o" default_radio2 ssid)" Home-6
check B "second 5G key" "$(opt "$o" default_radio2 key)" pass-5g-5678
check B "second 5G encryption" "$(opt "$o" default_radio2 encryption)" psk2
check B "6G ssid" "$(opt "$o" default_radio3 ssid)" Home-6

# C: stale key_5gh without ssid_5gh: the third band follows 5G entirely
run_case C ssid=Home passphrase=pass-2g-1234 ssid_5g=Home-5 key_5g=pass-5g-5678 \
	key_5gh=stale-key-000 encryption_5gh=psk2
o="$T/out.C"
check C "second 5G ssid" "$(opt "$o" default_radio2 ssid)" Home-5
check C "second 5G key" "$(opt "$o" default_radio2 key)" pass-5g-5678
check C "second 5G encryption" "$(opt "$o" default_radio2 encryption)" sae-mixed

# D: long 2.4G name: cut to fit the suffix in 32 bytes, not inside a character
run_case D "ssid=ABCDEFGHIJKLMNOPQRSTUVWXYZa$(printf '\344\275\240')" passphrase=pass-2g-1234
o="$T/out.D"
check D "5G ssid" "$(opt "$o" default_radio1 ssid)" ABCDEFGHIJKLMNOPQRSTUVWXYZa-5G

# E: unification on: one SSID everywhere
run_case E ssid=Home passphrase=pass-2g-1234 smart_connect=1 ssid_5g=Home-5
o="$T/out.E"
check E "5G ssid" "$(opt "$o" default_radio1 ssid)" Home
check E "6G ssid" "$(opt "$o" default_radio3 ssid)" Home

# No enabled AP may be open
check_no_open() {
	n="$(awk '
		$1 == "config" { if (ap && dis != "1" && (enc == "" || enc == "none")) bad++; ap = ($2 == "wifi-iface"); dis = ""; enc = "" }
		$1 == "option" && $2 == "disabled" { dis = $3; gsub(/\047/, "", dis) }
		$1 == "option" && $2 == "encryption" { enc = $3; gsub(/\047/, "", enc) }
		END { if (ap && dis != "1" && (enc == "" || enc == "none")) bad++; print bad + 0 }' "$2")"
	check "$1" "open enabled APs" "$n" 0
}

# F: short 5G key (set through plain uci): the 5G APs stay as they are, not open
run_case F ssid=Home passphrase=pass-2g-1234 key_5g=short
o="$T/out.F"
check F "2G ssid" "$(opt "$o" default_radio0 ssid)" Home
check F "5G ssid kept" "$(opt "$o" default_radio1 ssid)" User-radio1
check F "5G key kept" "$(opt "$o" default_radio1 key)" userkey99
check F "5G encryption kept" "$(opt "$o" default_radio1 encryption)" psk2
check_no_open F "$o"

# G: 64 hex digits are a valid key; 64 other characters are not
run_case G ssid=Home passphrase=0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef
o="$T/out.G"
check G "2G key" "$(opt "$o" default_radio0 key)" 0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef
run_case G2 ssid=Home passphrase=0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdeg
o="$T/out.G2"
check G2 "2G ssid kept" "$(opt "$o" default_radio0 ssid)" User-radio0
check_no_open G2 "$o"

# H: guest with a short key: no guest AP rather than an open one
run_case H ssid=Home passphrase=pass-2g-1234 guest_enabled=1 guest_ssid=Guest guest_key=abc
o="$T/out.H"
check H "guest AP" "$(grep -c "zmesh_guest_" "$o" || true)" 0
check_no_open H "$o"

if [ "$fails" -ne 0 ]; then
	echo "$fails check(s) FAILED"
	exit 1
fi
echo "all sync-local-wifi band checks passed"
