#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
#
# Host test: lifting an FTTR unbind (rejoin, quick setup Mesh off->on) makes
# an unbound agent an agent again; other units keep their role.
#
#   UCODE=/path/to/ucode [UCODE_LIB=/path/to/lib] sh tests/test_rejoin.sh
#
# Needs a host ucode with the uci and fs modules; the ubus import is dropped. Each case
# runs in a private user + mount namespace (unshare -rm) with a scratch copy
# of /etc bound over /etc.

set -eu

HERE="$(cd "$(dirname "$0")" && pwd)"
RPC="${RPC:-$HERE/../root/usr/share/rpcd/ucode/luci.zmesh}"
UCODE="${UCODE:-ucode}"
UCODE_LIB="${UCODE_LIB:-}"
export UCODE UCODE_LIB
T="$(mktemp -d)"
trap 'rm -rf "$T"' EXIT
# The ubus module is not needed by these methods: drop its import
mkdir -p "$T/stub"
# RoomPON marker: a scratch path, present only where a case creates it
sed -e "s|^import { connect } from 'ubus';|const connect = null;|" \
    -e "s|^const RP_MARK = .*|const RP_MARK = '$T/rpmark';|" \
    "$RPC" > "$T/stub/luci.zmesh"
fails=0

# run <case> <zmesh global options...> -- <harness args>
run() {
	name="$1"; shift
	rm -rf "$T/etc"; mkdir -p "$T/etc"
	cp -a /etc/. "$T/etc/" 2>/dev/null || true
	mkdir -p "$T/etc/config"
	{
		echo "config zmesh 'global'"
		while [ "$1" != "--" ]; do printf "\toption %s '%s'\n" "${1%%=*}" "${1#*=}"; shift; done
	} > "$T/etc/config/zmesh"
	shift
	unshare -rm sh -c '
		mount --bind "$1/etc" /etc || exit 90
		cd "$1/stub" && shift
		LD_LIBRARY_PATH="$UCODE_LIB" "$UCODE" "$@"
	' sh "$T" "$HERE/test_rejoin.uc" "$T/stub/luci.zmesh" "$@" > "$T/out.$name" 2>&1 || true
}

# want <case> <jsonfilter-free grep pattern>
want() {
	if grep -q "$2" "$T/out.$1"; then
		echo "ok   $1: $2"
	else
		echo "FAIL $1: $2"; sed 's/^/     /' "$T/out.$1"
		fails=$((fails + 1))
	fi
}

UNBOUND="enabled=1 role=controller onboard_state=standalone user_disabled=1 passphrase=x12345678 ssid=Mesh-Test"

# 1. Mesh on, unbound by this firmware (unbound_role recorded): rejoin -> agent
run r1 $UNBOUND unbound_role=agent -- rejoin
want r1 '"role_restored": true'
want r1 '"role": "agent"'
want r1 '"onboard_state": "unconfigured"'
want r1 '"user_disabled": null'
want r1 '"unbound_role": null'
want r1 '"agent_started": true'
want r1 '"zmeshd_restarted": true'

# 2. Mesh off (c2): rejoin -> agent, zmeshd not started
run r2 enabled=0 role=controller onboard_state=standalone user_disabled=1 unbound_role=agent -- rejoin
want r2 '"role": "agent"'
want r2 '"agent_started": true'
want r2 '"zmeshd_restarted": false'

# 3. Unbound by older firmware (no record), Lite edition -> agent
run r3 $UNBOUND edition_applied=lite -- rejoin
want r3 '"role": "agent"'

# 4. No record, Full edition: role kept (may be the main router)
run r4 $UNBOUND edition_applied=full -- rejoin
want r4 '"role_restored": false'
want r4 '"role": "controller"'
want r4 '"user_disabled": null'

# 5. Not unbound: rejoin changes nothing
run r5 enabled=1 role=controller onboard_state=standalone unbound_role=agent -- rejoin
want r5 '"was_unbound": false'
want r5 '"role": "controller"'

Q='{"enabled":true,"role":"controller","ssid":"Mesh-Test","key":"x12345678","encryption":"sae-mixed","smart_connect":false,"ssid_5g":"Mesh-Test_5G","key_5g":"x12345678"}'

# 6. Quick setup off->on on an unbound agent: agent, though the form says controller
run q1 enabled=0 role=controller onboard_state=standalone user_disabled=1 unbound_role=agent -- quick "$Q"
want q1 '"ok": true'
want q1 '"role": "agent"'
want q1 '"onboard_state": "unconfigured"'
want q1 '"user_disabled": null'
want q1 '"unbound_role": null'
want q1 '"agent_started": true'

# 7. Next save with Mesh already on: the chosen controller role is kept
run q2 enabled=1 role=agent onboard_state=unconfigured -- quick "$Q"
want q2 '"role": "controller"'
want q2 '"agent_started": false'

# 8. Off->on without an unbind: payload role as before
run q3 enabled=0 role=controller onboard_state=standalone -- quick "$Q"
want q3 '"role": "controller"'

Q_OFF='{"enabled":false,"role":"controller","ssid":"Mesh-Test","key":"x12345678","encryption":"sae-mixed","smart_connect":false}'

# 9. Mesh switched off, RoomPON not built in: zmeshd disabled and stopped
rm -f "$T/rpmark"
run q4 enabled=1 role=controller onboard_state=standalone -- quick "$Q_OFF"
want q4 '"enabled": "0"'
want q4 '"zmeshd_disabled": true'

# 10. Mesh switched off, RoomPON built in: zmeshd stays enabled and is
# restarted (its init runs it --mgmt-only for RoomPON, or nothing)
: > "$T/rpmark"
run q5 enabled=1 role=controller onboard_state=standalone -- quick "$Q_OFF"
want q5 '"enabled": "0"'
want q5 '"zmeshd_disabled": false'
want q5 '"zmeshd_restarted": true'
rm -f "$T/rpmark"

if [ "$fails" -ne 0 ]; then
	echo "$fails check(s) FAILED"
	exit 1
fi
echo "all luci.zmesh rejoin checks passed"
