#!/bin/sh
# Run on the target with an installed or extracted odhcpd. No physical ports.
set -eu
bin=$(readlink -f "${1:-/usr/sbin/odhcpd}")
test -x "$bin"
tmp=$(mktemp -d)
ns=v6guard$$
trap 'rm -rf "$tmp"' EXIT
ip netns add "$ns"
trap 'ip netns del "$ns"; rm -rf "$tmp"' EXIT
ip netns exec "$ns" sh -eu -s "$bin" "$tmp" <<'NS'
bin=$1
cd "$2"
ip link set lo up
ip link add br-test type bridge
ip link set br-test up
ip -6 addr add fe80::1/64 dev br-test nodad
ip -6 addr add 2001:db8:1::1/64 dev br-test nodad
for n in 2 3; do
	ip -6 neigh replace fe80::$n lladdr 02:00:00:00:00:0$n dev br-test nud permanent
done
nft 'add table inet test'
nft 'add chain inet test out { type filter hook output priority 0; policy accept; }'
for addr in fe80::2 fe80::3 ff02::1; do
	nft "add rule inet test out icmpv6 type nd-router-advert ip6 daddr $addr @th,48,16 0 counter"
	nft "add rule inet test out icmpv6 type nd-router-advert ip6 daddr $addr @th,48,16 != 0 counter"
done
touch network system
cat >dhcp <<'UCI'
config dhcp 'lan'
 option interface 'lan'
 option ifname 'br-test'
 option ra 'server'
 option ra_default '2'
 option dhcpv6 'server'
 option ra_mininterval '10'
 option ra_maxinterval '15'
UCI
policy() {
	printf "config policy 'lan'\n option mode '%s'\n list mac '02:00:00:00:00:0%s'\n" "$1" "$2" >ipv6guard
}
# Each pair is the number of withdrawal and positive-lifetime RAs,
# in order for client 2, client 3, then multicast.
check_counts() {
	sleep 2
	actual=$(nft list chain inet test out | awk '/counter packets/{for(i=1;i<=NF;i++) if ($i == "packets") printf "%d ",$(i+1)} END{print ""}')
	echo "$actual"
	[ "$actual" = "$1 " ] || { echo "Expected $1" >&2; exit 1; }
}
policy list 2
"$bin" -c "$PWD" -f -u -l 7 >log 2>&1 & pid=$!
trap 'kill "$pid" || :; wait "$pid" || :; tail -30 log' EXIT
check_counts "0 1 0 0 0 0"
policy list 3
kill -HUP "$pid"
check_counts "1 1 0 1 0 0"
policy block 3
kill -HUP "$pid"
check_counts "1 1 1 1 0 0"
policy all 3
kill -HUP "$pid"
check_counts "1 1 1 1 0 1"
echo "IPv6 guard RA tests passed"
NS
