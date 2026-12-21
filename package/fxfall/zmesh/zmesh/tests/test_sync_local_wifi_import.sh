#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
#
# Host test: the controller takeover of sync-local-wifi never weakens or
# rewrites the user's own Wi-Fi beyond what the Mesh profile asks for, and
# 91-zmesh-edition full keeps a Mesh the user switched off.
#
#   UCODE=/path/to/ucode [UCODE_LIB=/path/to/lib] sh tests/test_sync_local_wifi_import.sh
#
# Needs a host ucode with the uci and fs modules. sync-local-wifi runs on a
# scratch config directory (ZMESH_UCI_CONFDIR, ZMESH_DRY_RUN=1: no reload);
# 91-zmesh-edition runs against a minimal fake uci. Nothing outside the
# scratch directory is written.

set -eu

HERE="$(cd "$(dirname "$0")" && pwd)"
SCRIPT="$HERE/../files/sync-local-wifi.uc"
EDITION="$HERE/../files/91-zmesh-edition"
MIGRATE="$HERE/../files/90-zmesh-migrate"
UCODE="${UCODE:-ucode}"
UCODE_LIB="${UCODE_LIB:-}"
T="$(mktemp -d)"
trap 'rm -rf "$T"' EXIT
fails=0

# run_sync <name> <zmesh file> <wireless file>
run_sync() {
	name="$1"
	rm -rf "$T/c"
	mkdir -p "$T/c"
	cp "$2" "$T/c/zmesh"
	cp "$3" "$T/c/wireless"
	cp "$3" "$T/in.$name"
	ZMESH_UCI_CONFDIR="$T/c" ZMESH_DRY_RUN=1 \
	ZMESH_FT_RUNTIME_JSON="$T/none.json" ZMESH_CLUSTER_STATE_JSON="$T/none.json" \
	LD_LIBRARY_PATH="$UCODE_LIB" "$UCODE" ${UCODE_LIB:+-L "$UCODE_LIB/ucode"} \
		"$SCRIPT" 2> "$T/err.$name" || {
		echo "FAIL $name: script exit $?"; cat "$T/err.$name"; fails=$((fails + 1)); }
	cp "$T/c/wireless" "$T/out.$name"
	cp "$T/c/zmesh" "$T/zm.$name"
}

# opt <file> <section> <option>: value (lists: space separated) or <unset>
opt() {
	awk -v s="$2" -v o="$3" '
		$1 == "config" { gsub(/\047/, "", $3); cur = $3 }
		cur == s && ($1 == "option" || $1 == "list") && $2 == o {
			v = $0; sub(/^[ \t]*(option|list)[ \t]+[^ \t]+[ \t]+/, "", v); gsub(/\047/, "", v)
			r = (f ? r " " : "") v; f = 1 }
		END { print (f ? r : "<unset>") }' "$1"
}

check() {
	if [ "$3" = "$4" ]; then
		echo "ok   $1: $2 = $3"
	else
		echo "FAIL $1: $2 = '$3', want '$4'"
		fails=$((fails + 1))
	fi
}

# The user's wireless file is left byte for byte as it was
same() {
	if cmp -s "$T/in.$1" "$T/out.$1"; then
		echo "ok   $1: wireless untouched"
	else
		echo "FAIL $1: wireless changed"
		diff "$T/in.$1" "$T/out.$1" || true
		fails=$((fails + 1))
	fi
}

ZM_IMPORT="config zmesh 'global'
	option enabled '1'
	option role 'controller'
	option onboard_state 'standalone'
	option ssid 'ZMesh'
	option passphrase ''
	option encryption 'sae-mixed'
	option smart_connect '0'
	option import_local_wifi '1'
"
printf '%s' "$ZM_IMPORT" > "$T/zm_import"

radios() {
	cat <<-'EOF'
	config wifi-device 'radio0'
		option band '2g'
		option channel '1'

	config wifi-device 'radio1'
		option band '5g'
		option channel '36'

	EOF
}

# --- 1. OWE on 5G: not carried by the profile, nothing imported or changed
{ radios; cat <<-'EOF'
config wifi-iface 'default_radio0'
	option device 'radio0'
	option network 'lan'
	option mode 'ap'
	option ssid 'Home'
	option encryption 'psk2'
	option key 'homekey123'

config wifi-iface 'default_radio1'
	option device 'radio1'
	option network 'lan'
	option mode 'ap'
	option ssid 'Home-OWE'
	option encryption 'owe'
EOF
} > "$T/w1"
run_sync owe "$T/zm_import" "$T/w1"
same owe
check owe "profile ssid" "$(opt "$T/zm.owe" global ssid)" "ZMesh"
check owe "import flag kept" "$(opt "$T/zm.owe" global import_local_wifi)" "1"

# --- 2. Enterprise / SAE-ext style modes are never turned into sae-mixed
# and an SAE-only AP is never imported in a form the agents get as mixed
for enc in wpa3 wpa2 sae-ext sae-compat psk3 sae+ccmp; do
	{ radios; cat <<-EOF
	config wifi-iface 'default_radio0'
		option device 'radio0'
		option network 'lan'
		option mode 'ap'
		option ssid 'Corp'
		option encryption '$enc'
		option key 'corpkey1234'
	EOF
	} > "$T/w2"
	run_sync "enc-$enc" "$T/zm_import" "$T/w2"
	same "enc-$enc"
	check "enc-$enc" "profile ssid" "$(opt "$T/zm.enc-$enc" global ssid)" "ZMesh"
done

# --- 3. Faithful import: per-band names and modes kept, nothing weakened
{ radios; cat <<-'EOF'
config wifi-iface 'default_radio0'
	option device 'radio0'
	option network 'lan'
	option mode 'ap'
	option ssid 'Home-2G'
	option encryption 'psk2+ccmp'
	option key 'key-2g-123'
	option macfilter 'deny'
	list maclist '00:11:22:33:44:55'

config wifi-iface 'default_radio1'
	option device 'radio1'
	option network 'lan'
	option mode 'ap'
	option ssid 'Home-5G'
	option encryption 'sae'
	option key 'key-5g-456'
EOF
} > "$T/w3"
run_sync import "$T/zm_import" "$T/w3"
o="$T/out.import"; z="$T/zm.import"
check import "profile ssid" "$(opt "$z" global ssid)" "Home-2G"
check import "profile encryption" "$(opt "$z" global encryption)" "psk2+ccmp"
check import "profile ssid_5g" "$(opt "$z" global ssid_5g)" "Home-5G"
check import "profile encryption_5g" "$(opt "$z" global encryption_5g)" "sae"
check import "smart_connect" "$(opt "$z" global smart_connect)" "0"
check import "import flag cleared" "$(opt "$z" global import_local_wifi)" "<unset>"
check import "2G ssid" "$(opt "$o" default_radio0 ssid)" "Home-2G"
check import "2G encryption" "$(opt "$o" default_radio0 encryption)" "psk2+ccmp"
check import "2G key" "$(opt "$o" default_radio0 key)" "key-2g-123"
check import "5G ssid" "$(opt "$o" default_radio1 ssid)" "Home-5G"
check import "5G encryption" "$(opt "$o" default_radio1 encryption)" "sae"
check import "5G key" "$(opt "$o" default_radio1 key)" "key-5g-456"
check import "2G no saved ssid" "$(opt "$o" default_radio0 zmesh_orig_ssid)" "<unset>"
check import "2G no saved encryption" "$(opt "$o" default_radio0 zmesh_orig_encryption)" "<unset>"
check import "user MAC filter kept" "$(opt "$o" default_radio0 macfilter)" "deny"
check import "user MAC list kept" "$(opt "$o" default_radio0 maclist)" "00:11:22:33:44:55"
check import "fronthaul 802.11k added" "$(opt "$o" default_radio0 ieee80211k)" "1"

# --- 4. Wi-Fi 7 MLO AP only: imported from it, the MLO AP is not rewritten
{ radios; cat <<-'EOF'
config wifi-iface 'mld0'
	list device 'radio0'
	list device 'radio1'
	option mlo '1'
	option network 'lan'
	option mode 'ap'
	option ssid 'Home-MLO'
	option encryption 'sae'
	option key 'mlo-key-789'
EOF
} > "$T/w4"
run_sync mlo "$T/zm_import" "$T/w4"
same mlo
check mlo "profile ssid" "$(opt "$T/zm.mlo" global ssid)" "Home-MLO"
check mlo "profile ssid_5g" "$(opt "$T/zm.mlo" global ssid_5g)" "Home-MLO"
check mlo "profile key" "$(opt "$T/zm.mlo" global passphrase)" "mlo-key-789"

# --- 5. MLO AP next to per-band APs: per-band APs imported, MLO AP untouched
{ cat "$T/w3"; cat <<-'EOF'

config wifi-iface 'mld0'
	list device 'radio0'
	list device 'radio1'
	option mlo '1'
	option network 'lan'
	option mode 'ap'
	option ssid 'Home-MLO'
	option encryption 'sae'
	option key 'mlo-key-789'
EOF
} > "$T/w5"
run_sync mlo-mix "$T/zm_import" "$T/w5"
check mlo-mix "profile ssid" "$(opt "$T/zm.mlo-mix" global ssid)" "Home-2G"
check mlo-mix "MLO ssid" "$(opt "$T/out.mlo-mix" mld0 ssid)" "Home-MLO"
check mlo-mix "MLO untouched" "$(opt "$T/out.mlo-mix" mld0 ieee80211k)" "<unset>"

# --- 6. Wired-only router: Wi-Fi switched off, nothing imported or changed
{ cat <<-'EOF'
config wifi-device 'radio0'
	option band '2g'
	option disabled '1'

config wifi-device 'radio1'
	option band '5g'

config wifi-iface 'default_radio0'
	option device 'radio0'
	option network 'lan'
	option mode 'ap'
	option ssid 'Home-2G'
	option encryption 'psk2'
	option key 'key-2g-123'

config wifi-iface 'default_radio1'
	option device 'radio1'
	option network 'lan'
	option mode 'ap'
	option ssid 'Home-5G'
	option encryption 'psk2'
	option key 'key-5g-456'
	option disabled '1'
EOF
} > "$T/w6"
run_sync wired "$T/zm_import" "$T/w6"
same wired
check wired "profile ssid" "$(opt "$T/zm.wired" global ssid)" "ZMesh"

# --- 7. Configured profile: a mode or key that cannot be applied leaves the AP
ZM_CONF="config zmesh 'global'
	option enabled '1'
	option role 'controller'
	option onboard_state 'configured'
	option ssid 'Mesh'
	option smart_connect '1'
"
for case in "owe:" "sae-mixed:short" "psk2:" "sae:$(printf '%065d' 0)"; do
	enc="${case%%:*}"; key="${case#*:}"
	printf "%s\toption encryption '%s'\n\toption passphrase '%s'\n" "$ZM_CONF" "$enc" "$key" > "$T/zm7"
	run_sync "prof-$enc" "$T/zm7" "$T/w3"
	same "prof-$enc"
done

# --- 8. Configured profile on 6 GHz: PSK becomes SAE, never weaker
{ cat <<-'EOF'
config wifi-device 'radio2'
	option band '6g'

config wifi-iface 'default_radio2'
	option device 'radio2'
	option network 'lan'
	option mode 'ap'
	option ssid 'Old6'
	option encryption 'owe'
EOF
} > "$T/w8"
printf "%s\toption encryption 'psk2'\n\toption passphrase 'meshkey123'\n\toption ssid_5gh 'Mesh-6G'\n" "$ZM_CONF" > "$T/zm8"
run_sync six "$T/zm8" "$T/w8"
check six "6G encryption" "$(opt "$T/out.six" default_radio2 encryption)" "sae"
check six "6G saved user encryption" "$(opt "$T/out.six" default_radio2 zmesh_orig_encryption)" "owe"

# --- 9. Mesh ACL on, then off again: the user's MAC filter comes back
printf "%s\toption encryption 'psk2'\n\toption passphrase 'meshkey123'\n\toption acl_mode 'allow'\n\tlist acl_mac 'aa:bb:cc:dd:ee:ff'\n" "$ZM_CONF" > "$T/zm9"
run_sync acl-on "$T/zm9" "$T/w3"
check acl-on "macfilter" "$(opt "$T/out.acl-on" default_radio0 macfilter)" "allow"
printf "%s\toption encryption 'psk2'\n\toption passphrase 'meshkey123'\n" "$ZM_CONF" > "$T/zm9b"
run_sync acl-off "$T/zm9b" "$T/out.acl-on"
check acl-off "macfilter" "$(opt "$T/out.acl-off" default_radio0 macfilter)" "deny"
check acl-off "maclist" "$(opt "$T/out.acl-off" default_radio0 maclist)" "00:11:22:33:44:55"
check acl-off "saved value consumed" "$(opt "$T/out.acl-off" default_radio0 zmesh_orig_macfilter)" "<unset>"

# --- 10. 91-zmesh-edition full on a minimal fake uci
mkdir -p "$T/bin"
cat > "$T/bin/uci" <<'EOF'
#!/bin/sh
# key=value store in $UCI_STORE: -q get / set / delete / batch / commit
[ "$1" = "-q" ] && shift
cmd="$1"; shift
case "$cmd" in
get)
	awk -v k="$1" 'index($0, k "=") == 1 { print substr($0, length(k) + 2); f = 1; exit }
		END { exit !f }' "$UCI_STORE" ;;
set)
	k="${1%%=*}"; v="${1#*=}"; v="${v#\'}"; v="${v%\'}"
	awk -v k="$k" 'index($0, k "=") != 1' "$UCI_STORE" > "$UCI_STORE.t"
	echo "$k=$v" >> "$UCI_STORE.t"; mv "$UCI_STORE.t" "$UCI_STORE" ;;
delete)
	awk -v k="$1" 'index($0, k "=") != 1' "$UCI_STORE" > "$UCI_STORE.t"
	mv "$UCI_STORE.t" "$UCI_STORE" ;;
commit) ;;
batch)
	while read -r c a; do
		[ -n "$c" ] && "$0" "$c" "$a"
	done ;;
esac
exit 0
EOF
chmod 0755 "$T/bin/uci"
sed -e "s#/etc/config/zmesh#$T/zmesh.cfg#" -e "s#@ZMESH_EDITION@#full#" "$EDITION" > "$T/91"
: > "$T/zmesh.cfg"

# run_edition <name> <key=value lines>
run_edition() {
	printf '%s\n' "$2" > "$T/store.$1"
	UCI_STORE="$T/store.$1" PATH="$T/bin:$PATH" sh "$T/91" || {
		echo "FAIL edition $1: exit $?"; fails=$((fails + 1)); }
}
get() {
	v="$(grep "^zmesh\.global\.$2=" "$T/store.$1" | head -n1)"
	[ -n "$v" ] && echo "${v#*=}" || echo "<unset>"
}

run_edition fresh "zmesh.global.enabled=1
zmesh.global.role=controller"
check ed-fresh enabled "$(get fresh enabled)" "1"
check ed-fresh import_local_wifi "$(get fresh import_local_wifi)" "1"
check ed-fresh edition_applied "$(get fresh edition_applied)" "full"

run_edition off "zmesh.global.enabled=0
zmesh.global.role=controller"
check ed-off "enabled (user's off kept)" "$(get off enabled)" "0"
check ed-off "no import" "$(get off import_local_wifi)" "<unset>"
check ed-off edition_applied "$(get off edition_applied)" "full"

run_edition lite "zmesh.global.enabled=0
zmesh.global.role=agent
zmesh.global.onboard_state=unconfigured
zmesh.global.edition_applied=lite"
check ed-lite enabled "$(get lite enabled)" "1"
check ed-lite role "$(get lite role)" "controller"
check ed-lite import_local_wifi "$(get lite import_local_wifi)" "1"

run_edition slave "zmesh.global.enabled=0
zmesh.global.role=agent
zmesh.global.onboard_state=unconfigured
zmesh.global.fttr_slave=1
zmesh.global.edition_applied=lite"
check ed-slave enabled "$(get slave enabled)" "0"
check ed-slave role "$(get slave role)" "agent"

run_edition unbound "zmesh.global.enabled=0
zmesh.global.role=controller
zmesh.global.user_disabled=1"
check ed-unbound enabled "$(get unbound enabled)" "0"
check ed-unbound "edition still recorded" "$(get unbound edition_applied)" "full"

# --- 11. 90-zmesh-migrate: a zte-meshd wired controller (master) stays one
sed -e "s#/etc/config/zte_mesh#$T/zte_mesh.cfg#" "$MIGRATE" > "$T/90"
: > "$T/zte_mesh.cfg"
run_migrate() {
	printf '%s\n' "$2" > "$T/store.$1"
	UCI_STORE="$T/store.$1" PATH="$T/bin:$PATH" sh "$T/90" || {
		echo "FAIL migrate $1: exit $?"; fails=$((fails + 1)); }
}
run_migrate master "zte_mesh.global.enabled=1
zte_mesh.global.role=master
zte_mesh.global.ssid=ZWRT"
check mig-master role "$(get master role)" "master"
check mig-master "no Wi-Fi import" "$(get master import_local_wifi)" "<unset>"
run_migrate main "zte_mesh.global.enabled=1
zte_mesh.global.role=main
zte_mesh.global.ssid=ZWRT"
check mig-main role "$(get main role)" "controller"
check mig-main "Wi-Fi import" "$(get main import_local_wifi)" "1"

if [ "$fails" -ne 0 ]; then
	echo "$fails failure(s)"
	exit 1
fi
echo "all sync-local-wifi import / edition checks passed"
