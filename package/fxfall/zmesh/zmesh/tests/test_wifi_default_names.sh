#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
#
# Host test for wifi-default-names (FTTR unbind): the LAN APs get the
# default per-band names, encryption and key stay as before the unbind, a
# Mesh profile in use follows, and a later controller sync-local-wifi run
# keeps the default names.
#
#   UCODE=/path/to/ucode [UCODE_LIB=/path/to/lib] sh tests/test_wifi_default_names.sh
#
# Needs a host ucode with the uci and fs modules. Each case runs in a private
# user + mount namespace (unshare -rm) with a scratch copy of /etc bound over
# /etc. Nothing outside the scratch directory is written.

set -eu

HERE="$(cd "$(dirname "$0")" && pwd)"
SCRIPT="$HERE/../files/wifi-default-names.uc"
SYNC="$HERE/../files/sync-local-wifi.uc"
UCODE="${UCODE:-ucode}"
UCODE_LIB="${UCODE_LIB:-}"
export UCODE UCODE_LIB
T="$(mktemp -d)"
trap 'rm -rf "$T"' EXIT
fails=0

# setup <wireless file> <zmesh file> [pre-unbind wireless file]
setup() {
	rm -rf "$T/etc" "$T/pre"
	mkdir -p "$T/etc"
	cp -a /etc/. "$T/etc/" 2>/dev/null || true
	rm -f "$T/etc/board.json"
	mkdir -p "$T/etc/config"
	cp "$1" "$T/etc/config/wireless"
	cp "$2" "$T/etc/config/zmesh"
	if [ -n "${3:-}" ]; then
		mkdir -p "$T/pre"
		cp "$3" "$T/pre/wireless"
	fi
}

# ucode_run <name> <script> [args]: in the namespace, /etc = scratch
ucode_run() {
	name="$1"; shift
	unshare -rm sh -c '
		mount --bind "$1/etc" /etc || exit 90
		shift
		LD_LIBRARY_PATH="$UCODE_LIB" "$UCODE" "$@"
	' sh "$T" "$@" || { echo "FAIL $name: script exit $?"; fails=$((fails + 1)); }
	cp "$T/etc/config/wireless" "$T/wl.$name"
	cp "$T/etc/config/zmesh" "$T/zm.$name"
}

# opt <file> <section> <option>: value or <unset>
opt() {
	awk -v s="$2" -v o="$3" '
		$1 == "config" { gsub(/\047/, "", $3); cur = $3 }
		cur == s && $1 == "option" && $2 == o { v = $0; sub(/^[ \t]*option[ \t]+[^ \t]+[ \t]+/, "", v); gsub(/\047/, "", v); print v; f = 1; exit }
		END { if (!f) print "<unset>" }' "$1"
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

# LAN AP: <radio> <ssid> <encryption> [key] [extra option lines]
ap() {
	printf "config wifi-iface 'default_%s'\n\toption device '%s'\n\toption network 'lan'\n\toption mode 'ap'\n\toption ssid '%s'\n\toption encryption '%s'\n" "$1" "$1" "$2" "$3"
	[ -n "${4:-}" ] && printf "\toption key '%s'\n" "$4"
	[ -n "${5:-}" ] && printf "%b" "$5"
	printf "\toption disabled '0'\n\n"
}

# Mesh profile: <role> <enabled> [option=value ...]
zmesh() {
	printf "config zmesh 'global'\n\toption role '%s'\n\toption enabled '%s'\n" "$1" "$2"
	shift 2
	for kv in "$@"; do printf "\toption %s '%s'\n" "${kv%%=*}" "${kv#*=}"; done
}

# Unbound slave with the controller's Wi-Fi, as the unbind leaves it
mesh_wl() {
	radio radio0 2g; ap radio0 Mesh-Test sae-mixed meshkey123
	radio radio1 5g; ap radio1 Mesh-Test_5G sae-mixed meshkey123
	printf "config wifi-iface 'zmesh_guest_radio0'\n\toption device 'radio0'\n\toption network 'lan'\n\toption mode 'ap'\n\toption ssid 'Guest-Test'\n\toption encryption 'psk2'\n\toption key 'guestkey12'\n\n"
	printf "config wifi-iface 'iot_ap'\n\toption device 'radio0'\n\toption network 'iot'\n\toption mode 'ap'\n\toption ssid 'Other-Net'\n\toption encryption 'psk2'\n\toption key 'otherkey12'\n\n"
}
MESH_PROFILE="ssid=Mesh-Test ssid_5g=Mesh-Test_5G passphrase=meshkey123 encryption=sae-mixed onboard_state=standalone"

# A: no adoption backup (bench case): live config = pre-unbind config
mesh_wl > "$T/wl.in"
# shellcheck disable=SC2086
zmesh controller 1 $MESH_PROFILE > "$T/zm.in"
setup "$T/wl.in" "$T/zm.in" "$T/wl.in"
ucode_run A "$SCRIPT" --keep-from "$T/pre"
w="$T/wl.A"; z="$T/zm.A"
check A "2G ssid" "$(opt "$w" default_radio0 ssid)" ZWRT-2G
check A "5G ssid" "$(opt "$w" default_radio1 ssid)" ZWRT-5G
check A "2G encryption" "$(opt "$w" default_radio0 encryption)" sae-mixed
check A "2G key" "$(opt "$w" default_radio0 key)" meshkey123
check A "5G encryption" "$(opt "$w" default_radio1 encryption)" sae-mixed
check A "5G key" "$(opt "$w" default_radio1 key)" meshkey123
check A "guest AP untouched" "$(opt "$w" zmesh_guest_radio0 ssid)" Guest-Test
check A "non-LAN AP untouched" "$(opt "$w" iot_ap ssid)" Other-Net
check A "profile ssid" "$(opt "$z" global ssid)" ZWRT-2G
check A "profile ssid_5g" "$(opt "$z" global ssid_5g)" ZWRT-5G
check A "profile passphrase" "$(opt "$z" global passphrase)" meshkey123
check A "profile encryption" "$(opt "$z" global encryption)" sae-mixed
check_no_open A "$w"

# A2: the unbound unit then starts as an enabled controller: the takeover by
# sync-local-wifi keeps the default names and the key
cp "$T/wl.A" "$T/wl.in"; cp "$T/zm.A" "$T/zm.in"
setup "$T/wl.in" "$T/zm.in"
ucode_run A2 "$SYNC" --no-reload
w="$T/wl.A2"
check A2 "2G ssid after controller sync" "$(opt "$w" default_radio0 ssid)" ZWRT-2G
check A2 "5G ssid after controller sync" "$(opt "$w" default_radio1 ssid)" ZWRT-5G
check A2 "2G key after controller sync" "$(opt "$w" default_radio0 key)" meshkey123
check A2 "5G encryption after controller sync" "$(opt "$w" default_radio1 encryption)" sae-mixed
check_no_open A2 "$w"

# A3: running it again changes nothing
cp "$T/wl.A" "$T/wl.in"; cp "$T/zm.A" "$T/zm.in"
setup "$T/wl.in" "$T/zm.in" "$T/wl.A"
ucode_run A3 "$SCRIPT" --keep-from "$T/pre"
check A3 "wireless unchanged" "$(cmp -s "$T/wl.A" "$T/wl.A3" && echo same || echo differs)" same
check A3 "zmesh unchanged" "$(cmp -s "$T/zm.A" "$T/zm.A3" && echo same || echo differs)" same

# A4: profile with the controller's name but no key: names default, the
# AP key copied in, so a controller sync neither renames nor opens the AP
mesh_wl > "$T/wl.in"
zmesh controller 1 ssid=Mesh-Test ssid_5g=Mesh-Test_5G passphrase= > "$T/zm.in"
setup "$T/wl.in" "$T/zm.in" "$T/wl.in"
ucode_run A4 "$SCRIPT" --keep-from "$T/pre"
check A4 "profile ssid" "$(opt "$T/zm.A4" global ssid)" ZWRT-2G
check A4 "profile passphrase from AP" "$(opt "$T/zm.A4" global passphrase)" meshkey123
cp "$T/wl.A4" "$T/wl.in"; cp "$T/zm.A4" "$T/zm.in"
setup "$T/wl.in" "$T/zm.in"
# As zmeshd.init runs it (no flags); --no-reload only skips the Wi-Fi reload
ucode_run A5 "$SYNC" --no-reload
check A5 "2G ssid after controller sync" "$(opt "$T/wl.A5" default_radio0 ssid)" ZWRT-2G
check A5 "5G key after controller sync" "$(opt "$T/wl.A5" default_radio1 key)" meshkey123
check_no_open A5 "$T/wl.A5"

# B: the restored backup is the open firmware default: names default, the
# pre-unbind security comes back (never an open AP)
{ radio radio0 2g; ap radio0 ZWRT-2G none; radio radio1 5g; ap radio1 ZWRT-5G none; } > "$T/wl.bak"
mesh_wl > "$T/wl.pre"
zmesh agent 0 ssid=ZMesh passphrase= > "$T/zm.in"
setup "$T/wl.bak" "$T/zm.in" "$T/wl.pre"
ucode_run B "$SCRIPT" --keep-from "$T/pre"
w="$T/wl.B"; z="$T/zm.B"
check B "2G ssid" "$(opt "$w" default_radio0 ssid)" ZWRT-2G
check B "2G encryption" "$(opt "$w" default_radio0 encryption)" sae-mixed
check B "2G key" "$(opt "$w" default_radio0 key)" meshkey123
check B "5G encryption" "$(opt "$w" default_radio1 encryption)" sae-mixed
check B "5G key" "$(opt "$w" default_radio1 key)" meshkey123
check B "default profile untouched" "$(opt "$z" global ssid)" ZMesh
check B "default profile no key" "$(opt "$z" global passphrase)" ""
check_no_open B "$w"

# B2: open before the unbind, secured backup: the backup's security stays
{ radio radio0 2g; ap radio0 Own-2G psk2 ownkey123; radio radio1 5g; ap radio1 Own-5G psk2 ownkey123; } > "$T/wl.bak"
{ radio radio0 2g; ap radio0 Mesh-Test none; radio radio1 5g; ap radio1 Mesh-Test_5G none; } > "$T/wl.open"
zmesh agent 0 > "$T/zm.in"
setup "$T/wl.bak" "$T/zm.in" "$T/wl.open"
ucode_run B2 "$SCRIPT" --keep-from "$T/pre"
w="$T/wl.B2"
check B2 "2G ssid" "$(opt "$w" default_radio0 ssid)" ZWRT-2G
check B2 "2G encryption (backup)" "$(opt "$w" default_radio0 encryption)" psk2
check B2 "2G key (backup)" "$(opt "$w" default_radio0 key)" ownkey123
check B2 "5G key (backup)" "$(opt "$w" default_radio1 key)" ownkey123
check_no_open B2 "$w"

# C: the backup holds the controller's names and an older key
{ radio radio0 2g; ap radio0 Mesh-Test psk2 oldkey123; radio radio1 5g; ap radio1 Mesh-Test_5G psk2 oldkey123; } > "$T/wl.bak"
# shellcheck disable=SC2086
zmesh agent 1 ssid=Mesh-Test ssid_5g=Mesh-Test_5G passphrase=oldkey123 encryption=psk2 > "$T/zm.in"
setup "$T/wl.bak" "$T/zm.in" "$T/wl.pre"
ucode_run C "$SCRIPT" --keep-from "$T/pre"
w="$T/wl.C"; z="$T/zm.C"
check C "2G ssid" "$(opt "$w" default_radio0 ssid)" ZWRT-2G
check C "5G ssid" "$(opt "$w" default_radio1 ssid)" ZWRT-5G
check C "2G encryption (live)" "$(opt "$w" default_radio0 encryption)" sae-mixed
check C "2G key (live)" "$(opt "$w" default_radio0 key)" meshkey123
check C "profile ssid" "$(opt "$z" global ssid)" ZWRT-2G
check C "profile passphrase follows AP" "$(opt "$z" global passphrase)" meshkey123
check C "profile encryption follows AP" "$(opt "$z" global encryption)" sae-mixed
check_no_open C "$w"

# D: the backup holds the user's own names: default names all the same
{ radio radio0 2g; ap radio0 Own-2G psk2 ownkey123; radio radio1 5g; ap radio1 Own-5G psk2 ownkey123; } > "$T/wl.bak"
zmesh agent 0 > "$T/zm.in"
setup "$T/wl.bak" "$T/zm.in"
ucode_run D "$SCRIPT"
w="$T/wl.D"
check D "2G ssid" "$(opt "$w" default_radio0 ssid)" ZWRT-2G
check D "5G ssid" "$(opt "$w" default_radio1 ssid)" ZWRT-5G
check D "2G key kept (no pre-unbind copy)" "$(opt "$w" default_radio0 key)" ownkey123
check D "2G encryption kept" "$(opt "$w" default_radio0 encryption)" psk2

# D2: as on the device (always --keep-from): the live key replaces the
# user's own backed-up key, the names are the defaults
setup "$T/wl.bak" "$T/zm.in" "$T/wl.pre"
ucode_run D2 "$SCRIPT" --keep-from "$T/pre"
w="$T/wl.D2"
check D2 "2G ssid" "$(opt "$w" default_radio0 ssid)" ZWRT-2G
check D2 "2G key (live)" "$(opt "$w" default_radio0 key)" meshkey123
check D2 "2G encryption (live)" "$(opt "$w" default_radio0 encryption)" sae-mixed

# E: saved user values (Mesh-off restore) get the default name too; an
# absent marker stays absent
{ radio radio0 2g; ap radio0 Mesh-Test sae-mixed meshkey123 "\toption zmesh_orig_ssid 'Mesh-Test'\n"
  radio radio1 5g; ap radio1 Mesh-Test_5G sae-mixed meshkey123 "\toption zmesh_orig_ssid '__unset__'\n"; } > "$T/wl.in"
zmesh controller 0 > "$T/zm.in"
setup "$T/wl.in" "$T/zm.in" "$T/wl.in"
ucode_run E "$SCRIPT" --keep-from "$T/pre"
w="$T/wl.E"
check E "2G saved ssid" "$(opt "$w" default_radio0 zmesh_orig_ssid)" ZWRT-2G
check E "5G saved ssid marker" "$(opt "$w" default_radio1 zmesh_orig_ssid)" __unset__
# Mesh off afterwards: the restore puts the default name back, not the controller's
cp "$w" "$T/wl.in"
setup "$T/wl.in" "$T/zm.in"
ucode_run E2 "$SYNC" --restore --no-reload
check E2 "2G ssid after Mesh-off restore" "$(opt "$T/wl.E2" default_radio0 ssid)" ZWRT-2G
check_no_open E2 "$T/wl.E2"

# F: dual-band unification on: off again, so the per-band defaults stay
# shellcheck disable=SC2086
mesh_wl > "$T/wl.in"
zmesh controller 1 $MESH_PROFILE smart_connect=1 > "$T/zm.in"
setup "$T/wl.in" "$T/zm.in" "$T/wl.in"
ucode_run F "$SCRIPT" --keep-from "$T/pre"
check F "smart_connect" "$(opt "$T/zm.F" global smart_connect)" 0
cp "$T/wl.F" "$T/wl.in"; cp "$T/zm.F" "$T/zm.in"
setup "$T/wl.in" "$T/zm.in"
ucode_run F2 "$SYNC" --no-reload
check F2 "5G ssid after controller sync" "$(opt "$T/wl.F2" default_radio1 ssid)" ZWRT-5G

# G: three radios (second 5G, 6G); a radio without a band option
{ radio radio0 2g; ap radio0 Mesh-Test sae-mixed meshkey123
  radio radio1 5g; ap radio1 Mesh-Test_5G sae-mixed meshkey123
  radio radio2 6g; ap radio2 Mesh-Test_6G sae meshkey123
  printf "config wifi-device 'radio3'\n\toption type 'mac80211'\n\toption channel '149'\n\n"
  ap radio3 Mesh-Test_5G2 sae-mixed meshkey123; } > "$T/wl.in"
# shellcheck disable=SC2086
zmesh controller 1 $MESH_PROFILE > "$T/zm.in"
setup "$T/wl.in" "$T/zm.in" "$T/wl.in"
ucode_run G "$SCRIPT" --keep-from "$T/pre"
w="$T/wl.G"; z="$T/zm.G"
check G "6G ssid" "$(opt "$w" default_radio2 ssid)" ZWRT-6G
check G "6G encryption" "$(opt "$w" default_radio2 encryption)" sae
check G "band-less 5G ssid" "$(opt "$w" default_radio3 ssid)" ZWRT-5G
check G "profile ssid_5gh" "$(opt "$z" global ssid_5gh)" ZWRT-6G
check G "profile encryption_5gh" "$(opt "$z" global encryption_5gh)" sae

# H: board.json Wi-Fi defaults win, as in mac80211.uc
mesh_wl > "$T/wl.in"
zmesh controller 0 > "$T/zm.in"
setup "$T/wl.in" "$T/zm.in"
printf '{ "wlan": { "defaults": { "country": "CN", "ssids": { "2g": { "ssid": "Board-2G" }, "all": { "ssid": "Board-WiFi" } } } } }\n' > "$T/etc/board.json"
ucode_run H "$SCRIPT"
check H "2G ssid from board.json" "$(opt "$T/wl.H" default_radio0 ssid)" Board-2G
check H "5G ssid from board.json" "$(opt "$T/wl.H" default_radio1 ssid)" Board-WiFi

if [ "$fails" -ne 0 ]; then
	echo "$fails check(s) FAILED"
	exit 1
fi
echo "all wifi-default-names checks passed"
