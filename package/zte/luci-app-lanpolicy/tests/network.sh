#!/bin/bash
# ucode + uci, iproute2, nft, dnsmasq, dig, Linux user namespaces
set -eu
cd "$(dirname "$0")/.."
exec unshare -Urn bash -eu -s <<'TEST'
t=$(mktemp -d)
trap 'jobs -pr | xargs -r kill 2>/dev/null || :; rm -rf "$t"' EXIT
mkdir "$t"/{current,config,bin}
cat > "$t/config/lanpolicy" <<'UCI'
config settings 'main'
 option enabled '1'
 option gateway '192.168.77.9'
 list proxy '02:00:00:00:00:01'
config deny
 option mac '02:00:00:00:00:01'
 option kind 'ip'
 option target '198.51.100.33/28'
config deny
 option mac '02:00:00:00:00:01'
 option kind 'ip'
 option target '2001:db8::500/64'
config deny
 option mac '02:00:00:00:00:01'
 option kind 'domain'
 option target 'ota.example.com'
UCI
lib=$PWD/root/usr/libexec/lanpolicy
ucode "$lib/render.uc" "$t/config" "$t/current"
nft -c -f "$t/current/policy.nft"
cp "$t/config/lanpolicy" "$t/config/orig"
for bad in 'bad/target' 'foo..bar' 'a;drop' 'a b'; do
	sed "s|ota.example.com|$bad|" "$t/config/orig" > "$t/config/lanpolicy"
	if ucode "$lib/render.uc" "$t/config" "$t/current" 2>/dev/null; then exit 1; fi
done
ip link set lo up
sysctl -qw net.ipv4.ip_forward=1 net.ipv6.conf.all.forwarding=1 net.ipv6.conf.default.accept_dad=0
ip link add br-lan type bridge
ip link set br-lan up
ip address add 192.168.77.1/24 dev br-lan
ip address add fd00::200/64 dev br-lan nodad
inside() { local pid=$1; shift; nsenter -t "$pid" -n "$@"; }
for n in 1 2 3; do
	unshare -n sleep 90 & p=$!
	until [ "$(readlink /proc/$p/ns/net)" != "$(readlink /proc/self/ns/net)" ]; do sleep .01; done
	ip link add p$n type veth peer name eth0 netns "$p"
	ip link set p$n up
	inside "$p" ip link set lo up
	inside "$p" ip link set eth0 address "02:00:00:00:00:0$n" up
	inside "$p" sysctl -qw net.ipv4.conf.eth0.accept_redirects=0
	if [ "$n" = 3 ]; then
		wan=$p
		ip addr add 198.51.100.1/24 dev p3
		ip addr add 2001:db8::1/64 dev p3 nodad
		inside "$p" ip addr add 198.51.100.34/24 dev eth0
		inside "$p" ip addr add 198.51.100.2/24 dev eth0
		inside "$p" ip addr add 2001:db8::2/64 dev eth0 nodad
		inside "$p" ip route add default via 198.51.100.1
		inside "$p" ip -6 route add default via 2001:db8::1
	else
		ip link set p$n master br-lan
		if [ "$n" = 1 ]; then client=$p addr=8; else am=$p addr=9; fi
		inside "$p" ip addr add 192.168.77.$addr/24 dev eth0
		inside "$p" ip addr add fd00::$addr/64 dev eth0 nodad
		inside "$p" ip route add default via 192.168.77.1
		inside "$p" ip -6 route add default via fd00::200
	fi
done
# Both next hops can answer, count only replies received via the synthetic AM40.
inside "$am" ip addr add 198.51.100.2/32 dev lo
inside "$am" nft 'table ip probe { chain input { type filter hook input priority 0; ip saddr 192.168.77.1 ip daddr 198.51.100.2 icmp type echo-request counter; }; }'
dnsmasq -d -C /dev/null --no-resolv --bind-interfaces --address=/example.com/203.0.113.1 >"$t/dns" 2>&1 &
dnsmasq -d -C "$t/current/"*.conf >"$t/filter" 2>&1 &
# Redirect all filesystem effects to the scratch directory. All routes, sysctls
# and firewall changes below are real, but confined to this network namespace.
sed -e "s@/var/run/lanpolicy@$t@g; s@/tmp/resolv.conf.d/lanpolicy@$t/resolv@g; s@/var/run/dnsmasq/@$t/pids/@g" \
    -e 's/sleep "$delay"/read -r _ < tick/' "$lib/watch" > "$t/watch"
cd "$t"
export PATH=$t/bin:$PATH
printf '#!/bin/sh\ncat health\n' >bin/curl
printf '#!/bin/sh\necho reload >> fw4.log\n' >bin/fw4
printf '#!/bin/sh\nucode -e '\''print(json(ARGV[0])[substr(ARGV[1],2)])'\'' "$2" "$4"\n' >bin/jsonfilter
chmod +x bin/*
mkfifo tick
exec 3<>tick
step() {
	echo "{\"dns\":$1,\"proxy\":$2}" >health
	rm -f status
	if [ ! -v monitor ]; then sh watch run & monitor=$!; else echo x >&3; fi
	for n in {1..150}; do [ ! -s status ] || break; sleep .02; done
	grep -q "\"dns\":$3,\"proxy\":$4" status || { cat status; exit 1; }
}
probe() { inside "$client" ping -nq -c 1 -W 1 "$1" >/dev/null; }
step true true 0 0
probe 198.51.100.2
step true true 1 1
grep -qx 'nameserver 192.168.77.9' resolv
probe 198.51.100.2
inside "$am" nft list chain ip probe input | grep 'counter packets 1 '
if probe 198.51.100.34 || probe 2001:db8::2; then echo 'deny bypass'; exit 1; fi
inside "$am" ping -nq -c 1 -W 1 198.51.100.34 >/dev/null
inside "$am" ping -nq -c 1 -W 1 2001:db8::2 >/dev/null
for server in 192.168.77.1 203.0.113.53 fd00::200; do
	for proto in +tcp +notcp; do
		inside "$client" dig @"$server" a.ota.example.com "$proto" +time=1 +tries=1 | grep 'status: NXDOMAIN'
	done
done
inside "$am" dig @192.168.77.1 a.ota.example.com +short | grep '^203.0.113.1$'
inside "$client" dig @192.168.77.1 other.example.com +short | grep '^203.0.113.1$'
step false true 1 1
step false true 0 1
grep -q '223.5.5.5' resolv
step true false 0 1
step true false 1 0
probe 198.51.100.2
inside "$am" nft list chain ip probe input | grep 'counter packets 1 '
step false false 1 0
step false false 0 0
step true true 0 0
step true true 1 1
probe 198.51.100.2
inside "$am" nft list chain ip probe input | grep 'counter packets 2 '
kill "$monitor"
wait "$monitor" || :
sh watch stop
! ip rule show | grep '^17440:'
! nft list tables | grep lanpolicy
probe 198.51.100.34
echo 'PASS: next hop + SNAT, IPv4/IPv6 address and DNS isolation, health transitions, cleanup'
TEST
