#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
#
# Host test: web address of FTTR slaves in luci.zmesh get_dashboard (ZWRT
# Lite slave by its br-lan MAC / DUID / management lease, stock slave by
# FDB + hostname), with and without zmeshd nodes.
#
#   UCODE=/path/to/ucode [UCODE_LIB=/path/to/lib] sh tests/test_fttr_web.sh
#
# Needs a host ucode with the uci and fs modules. The ubus import is replaced
# by a fake bus that answers only zte.fttr status from the fixture.

set -eu

HERE="$(cd "$(dirname "$0")" && pwd)"
RPC="${RPC:-$HERE/../root/usr/share/rpcd/ucode/luci.zmesh}"
UCODE="${UCODE:-ucode}"
UCODE_LIB="${UCODE_LIB:-}"
FX="$HERE/fttr_web"
T="$(mktemp -d)"
trap 'rm -rf "$T"' EXIT

sed -e "s|^import { connect } from 'ubus';|const connect = function() { return { list: function() { return []; }, call: function(o, m) { return (o == 'zte.fttr' \&\& m == 'status') ? global.__fake_fttr : null; } }; };|" \
    -e "s|'/tmp/dhcp.leases'|'$FX/dhcp.leases'|g" \
    -e "s|'/proc/net/arp'|'$FX/arp'|g" \
    -e "s|^const FTTR_FDB_PATH = .*|const FTTR_FDB_PATH = '$FX/fdb';|" \
    -e "s|^return { 'luci.zmesh': methods };|global.__t = { fttr_onu_web, fttr_mac_la_add, fttr_mgmt_net, fttr_read_web_maps, build_topology_nodes };\n&|" \
    "$RPC" > "$T/luci.zmesh"

grep -q "global.__t" "$T/luci.zmesh" || { echo "FAIL stub: export not inserted"; exit 1; }
grep -q "__fake_fttr" "$T/luci.zmesh" || { echo "FAIL stub: ubus import not replaced"; exit 1; }

cd "$T"
LD_LIBRARY_PATH="$UCODE_LIB" "$UCODE" "$HERE/test_fttr_web.uc" "$T/luci.zmesh" "$FX"
