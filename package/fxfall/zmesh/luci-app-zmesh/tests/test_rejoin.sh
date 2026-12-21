#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
#
# Host test: lifting an FTTR unbind (rejoin, quick setup Mesh off->on) makes
# an unbound agent an agent again; other units keep their role. The local
# unbind of a wired agent gives its APs the default Wi-Fi names.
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

Q_AG_OFF='{"enabled":false,"role":"agent","ssid":"Mesh-Test","key":"x12345678","encryption":"sae-mixed","smart_connect":false}'
Q_AG_ON='{"enabled":true,"role":"agent","ssid":"Mesh-Test","key":"x12345678","encryption":"sae-mixed","smart_connect":false}'

# 10a. Mesh switched off on an agent: recorded, so that zmesh-agent yields
run a1 enabled=1 role=agent onboard_state=bound -- quick "$Q_AG_OFF"
want a1 '"enabled": "0"'
want a1 '"role": "agent"'
want a1 '"user_disabled": "1"'
want a1 '"agent_kicked": true'

# 10b. Saved with Mesh off before: a waiting agent, stays one
run a2 enabled=0 role=agent onboard_state=unconfigured -- quick "$Q_AG_OFF"
want a2 '"user_disabled": null'
want a2 '"agent_kicked": false'

# 10c. Switched on again: lifted, still an agent
run a3 enabled=0 role=agent onboard_state=unconfigured user_disabled=1 -- quick "$Q_AG_ON"
want a3 '"enabled": "1"'
want a3 '"role": "agent"'
want a3 '"user_disabled": null'

# 10d. Switched on as controller on Lite: the chosen role is kept
run a4 enabled=0 role=agent user_disabled=1 edition_applied=lite -- quick "$Q"
want a4 '"role": "controller"'
want a4 '"user_disabled": null'

# 10e. The button lifts it too, Mesh stays off and the role agent
run a5 enabled=0 role=agent user_disabled=1 -- rejoin
want a5 '"enabled": "0"'
want a5 '"role": "agent"'
want a5 '"user_disabled": null'
want a5 '"agent_kicked": true'

# 10f. A controller switched off yields by its role, nothing is recorded
want q4 '"user_disabled": null'

# 11. Local unbind of a wired (not FTTR) agent: default Wi-Fi names, then controller
run u1 enabled=1 role=agent onboard_state=bound controller_id=02:00:00:00:00:01 -- unbind
want u1 '"ok": true'
want u1 '"role": "controller"'
want u1 '"onboard_state": "standalone"'
want u1 '"wifi_default_names": true'
want u1 '"zmeshd_restarted": true'

# 12. Local "unbind" on a controller: its own Wi-Fi names stay
run u2 enabled=1 role=controller onboard_state=standalone -- unbind
want u2 '"ok": true'
want u2 '"wifi_default_names": false'

# 13. Mesh off, not an FTTR slave: refused as before, nothing renamed
run u3 enabled=0 role=agent onboard_state=bound -- unbind
want u3 '"ok": false'
want u3 '"wifi_default_names": false'

# 14. Rejoin and quick setup never rename
want r1 '"wifi_default_names": false'
want q1 '"wifi_default_names": false'

if [ "$fails" -ne 0 ]; then
	echo "$fails check(s) FAILED"
	exit 1
fi
echo "all luci.zmesh rejoin checks passed"
