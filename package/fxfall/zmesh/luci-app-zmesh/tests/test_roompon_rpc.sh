#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
#
# Host test: luci.zmesh RoomPON methods against a fake zmesh-ctl.
#
#   UCODE=/path/to/ucode [UCODE_LIB=/path/to/lib] sh tests/test_roompon_rpc.sh
#
# Needs a host ucode with the fs module; the ubus import is dropped.

set -eu
HERE="$(cd "$(dirname "$0")" && pwd)"
RPC="${RPC:-$HERE/../root/usr/share/rpcd/ucode/luci.zmesh}"
UCODE="${UCODE:-ucode}"
T="$(mktemp -d)"
trap 'rm -rf "$T"' EXIT
mkdir -p "$T/rp"
: > "$T/sock"
cat > "$T/zmesh-ctl" <<EOS
#!/bin/sh
echo "\$*" > "$T/ctl.args"
cat "$T/ctl.reply"
EOS
chmod +x "$T/zmesh-ctl"
sed -e "s|^import { connect } from 'ubus';|const connect = null;|" \
    -e "s|^const CTL_BIN = .*|const CTL_BIN = '$T/zmesh-ctl';|" \
    -e "s|^const SOCK_PATH = .*|const SOCK_PATH = '$T/sock';|" \
    -e "s|^const RP_DIR = .*|const RP_DIR = '$T/rp/';|" \
    "$RPC" > "$T/luci.zmesh"
LD_LIBRARY_PATH="${UCODE_LIB:-}" "$UCODE" "$HERE/test_roompon_rpc.uc" "$T/luci.zmesh" "$T"
