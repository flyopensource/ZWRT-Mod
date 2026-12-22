#!/bin/bash
# Usage: bash test-ipv6guard.sh <patched-firewall4-source>
# Requires Linux user namespaces, iproute2, ping, python3, nft and ucode with fs/uci/ubus.
set -eu
exec unshare -Urn bash -eu -s -- "$(realpath "${1:?missing firewall4 source}")" <<'TEST'
share=$1/root/usr/share
tmp=$(mktemp -d)
trap 'kill ${cudp:-} ${wudp:-} ${tcp:-} ${server:-} ${client:-} ${wan:-} 2>/dev/null || true; rm -rf "$tmp"' EXIT
unshare -n sleep 60 & client=$!
unshare -n sleep 60 & wan=$!
inside() { local pid=$1; shift; nsenter -t "$pid" -n "$@"; }
for pid in "$client" "$wan"; do
	until [ "$(readlink /proc/$pid/ns/net)" != "$(readlink /proc/self/ns/net)" ]; do sleep 0.01; done
	inside "$pid" sysctl -qw net.ipv6.conf.default.accept_dad=0
	inside "$pid" ip link set lo up
done
sysctl -qw net.ipv6.conf.default.accept_dad=0 net.ipv6.conf.all.forwarding=1 net.ipv4.ip_forward=1
for n in 1 2; do
	if [ "$n" = 1 ]; then pid=$client dev=br-lan; else pid=$wan dev=wan0; fi
	ip link add "$dev" type veth peer name eth0 netns "$pid"
	ip link set "$dev" up
	ip -6 addr add "2001:db8:$n::1/64" dev "$dev" nodad
	ip addr add "192.0.$n.1/24" dev "$dev"
	inside "$pid" ip link set eth0 address "02:00:00:00:00:0$n" up
	inside "$pid" ip -6 addr add "2001:db8:$n::2/64" dev eth0 nodad
	inside "$pid" ip addr add "192.0.$n.2/24" dev eth0
	inside "$pid" ip -6 route add default via "2001:db8:$n::1"
	inside "$pid" ip route add default via "192.0.$n.1"
done

cat > "$tmp/render.uc" <<'UC'
{%
let fw4 = require('fw4');
fw4.cursor = require('uci').cursor(ARGV[0]);
fw4.state = { networks: { lan: { device: 'br-lan' } } };
fw4.resolve_offload_devices = () => ['br-lan', 'wan0'];
fw4.check_flowtable = () => ARGV[2] == 'reload';
for (let k in ['ipsets', 'helpers', 'zones', 'rules', 'redirects', 'includes'])
	fw4[k] = () => [];
fw4.default_option = k => index(k, 'reject') >= 0 ? 'port-unreachable' : false;
for (let k in ['input_policy', 'output_policy', 'forward_policy'])
	fw4[k] = () => 'accept';
fw4.forward_policy = () => 'drop';
include(ARGV[1], { fw4, type, exists, length, include });
%}
UC
mode=start
apply_policy() {
	local opt=mode
	case "$1" in 0|1) opt=enabled;; esac
	printf "config policy 'lan'\n\toption %s '%s'\n" "$opt" "$1" > "$tmp/ipv6guard"
	shift
	for mac; do printf "\tlist mac '%s'\n" "$mac" >> "$tmp/ipv6guard"; done
	ucode -S -T -L "$share/ucode" "$tmp/render.uc" "$tmp" \
		"$share/firewall4/templates/ruleset.uc" "$mode" > "$tmp/rules"
	# Do not load any host nftables includes.
	sed -i '/^[[:space:]]*include /d' "$tmp/rules"
	sed -i '/Handle forwarded flows/a\    iifname "br-lan" oifname "wan0" accept' "$tmp/rules"
	nft -f "$tmp/rules"
	mode=reload
}
probe() { inside "$client" ping -nq -c 1 -W 1 "$1" >/dev/null; }
check_blocked() {
	if probe 2001:db8:2::2; then echo 'Unexpected IPv6 forwarding' >&2; exit 1; fi
	probe 2001:db8:1::1
	probe 192.0.2.2
}

apply_policy 0
probe 2001:db8:2::2
apply_policy 1 02:00:00:00:00:01 02:AA:BB:CC:DD:EE
probe 2001:db8:2::2
# Confirm the output guards without running an RA or DHCPv6 daemon.
python3 - <<'PYTHON'
import socket
lan = socket.if_nametoindex("br-lan")
ra = socket.socket(socket.AF_INET6, socket.SOCK_RAW, socket.IPPROTO_ICMPV6)
dhcp = socket.socket(socket.AF_INET6, socket.SOCK_DGRAM)
dhcp.bind(("::", 547))
for sock, data, target in [
    (ra, bytes([134]) + bytes(15), ("ff02::1", 0, 0, lan)),
    (dhcp, b"test", ("2001:db8:1::2", 546)),
]:
    try:
        sock.sendto(data, target)
    except PermissionError:
        continue
    raise SystemExit("Missing LAN output guard")
PYTHON
# Keep the same TCP connection across the fw4 reload and send data both ways.
nsenter -t "$wan" -n python3 -c '
import socket, sys
from pathlib import Path
s = socket.socket(socket.AF_INET6)
s.settimeout(10)
s.bind(("2001:db8:2::2", 8080))
s.listen()
Path(sys.argv[1]).touch()
conn, _ = s.accept()
while data := conn.recv(1024):
    conn.sendall(data)
' "$tmp/ready" &
server=$!
for i in {1..100}; do [ ! -e "$tmp/ready" ] || break; sleep .02; done
nsenter -t "$client" -n python3 -c '
import socket, sys, time
from pathlib import Path
tmp = Path(sys.argv[1])
with socket.create_connection(("2001:db8:2::2", 8080), 2) as s:
    for i in range(8):
        s.sendall(b"a")
        assert s.recv(1) == b"a"
    (tmp / "connected").touch()
    for _ in range(250):
        if (tmp / "revoked").exists():
            break
        time.sleep(.02)
    else:
        sys.exit("Reload timed out")
    s.sendall(b"b")
    try:
        s.recv(1)
    except socket.timeout:
        pass
    else:
        sys.exit("Established TCP flow survived removal")
' "$tmp" &
tcp=$!
for i in {1..150}; do [ ! -e "$tmp/connected" ] || break; sleep .02; done
test -e "$tmp/connected"
# Keep the same UDP socket through two policy updates. An unrelated removal
# must preserve its reverse path, even without another outbound packet.
inside "$wan" python3 -c '
import socket, sys, time
from pathlib import Path
tmp=Path(sys.argv[1])
s=socket.socket(socket.AF_INET6, socket.SOCK_DGRAM)
s.settimeout(5)
s.bind(("2001:db8:2::2",45001))
(tmp/"udpready").touch()
_,peer=s.recvfrom(100)
s.sendto(b"before",peer)
for step in ["retained","revoked"]:
    for _ in range(200):
        if (tmp/step).exists(): break
        time.sleep(.02)
    else: sys.exit("no reload")
    s.sendto(step.encode(),peer)
' "$tmp" &
wudp=$!
for i in {1..100}; do [ ! -e "$tmp/udpready" ] || break; sleep .02; done
inside "$client" python3 -c '
import socket, sys
from pathlib import Path
tmp=Path(sys.argv[1])
s=socket.socket(socket.AF_INET6, socket.SOCK_DGRAM)
s.settimeout(3)
s.bind(("2001:db8:1::2",45000))
s.sendto(b"connect",("2001:db8:2::2",45001))
assert s.recv(100)==b"before"
(tmp/"udpconnected").touch()
assert s.recv(100)==b"retained"
(tmp/"stillconnected").touch()
try:
    s.recv(100)
except socket.timeout:
    pass
else:
    sys.exit("UDP reply survived removal")
' "$tmp" &
cudp=$!
for i in {1..150}; do [ ! -e "$tmp/udpconnected" ] || break; sleep .02; done
test -e "$tmp/udpconnected"
apply_policy list 02:00:00:00:00:01
touch "$tmp/retained"
for i in {1..150}; do [ ! -e "$tmp/stillconnected" ] || break; sleep .02; done
test -e "$tmp/stillconnected"
apply_policy list 02:AA:BB:CC:DD:EE
touch "$tmp/revoked"
wait "$tcp"
wait "$cudp"
wait "$wudp"
cudp= wudp=
tcp=
kill "$server"
server=
check_blocked
apply_policy 1
check_blocked
apply_policy 1 01:00:00:00:00:01 00:00:00:00:00:00 invalid
check_blocked
apply_policy block 02:00:00:00:00:01
check_blocked
apply_policy unknown 02:00:00:00:00:01
check_blocked
apply_policy all
probe 2001:db8:2::2
echo 'IPv6 guard forwarding tests passed'
TEST
