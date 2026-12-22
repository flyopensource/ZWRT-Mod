#!/bin/sh
# Run under a host ucode with fs/uci. Only the temporary UCI files are writable.
set -eu
app=$(cd "$(dirname "$0")/.." && pwd)
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
cd "$d"
mkdir delta
cat >network <<'EOF'
config interface 'lan'
	option ip6assign '60'
	list ip6class 'local'
EOF
printf "config dhcp 'lan'\n option interface 'lan'\n option ra 'disabled'\n" >dhcp
cp "$app/root/etc/config/ipv6guard" .
cat >fake.uc <<'EOF'
const bus = { call: function(obj) {
	if (obj == 'network.interface')
		return { interface: [{ interface: 'wan_6', up: true, 'ipv6-prefix': [{ address: '2001:db8::', mask: 64, valid: 900 }] }] };
	let mode = uci.get('ipv6guard', 'lan', 'mode');
	let clients = {};
	if (mode == 'list')
		for (let mac in uci.get('ipv6guard', 'lan', 'mac') || [])
			clients[mac] = {};
	return { server: !getenv('FAIL_RA'), guarded: mode == 'list' || mode == 'block', clients };
} };
function run(cmd) {
	if (index(cmd, 'fw4') == 0 && getenv('FAIL_FW'))
		return 1;
	return 0;
}
function fakeRules() {
	let mode = uci.get('ipv6guard', 'lan', 'mode');
	let rules = 'chain forward {\n';
	if (mode == 'block' || mode == 'list') {
		rules += 'jump ipv6guard\njump ipv6guard_reply\nIPv6 LAN reverse guard\nIPv6 LAN allowlist\n';
		if (mode == 'list')
			for (let m in uci.get('ipv6guard', 'lan', 'mac') || [])
				rules += 'ether saddr ' + m + ' update @v6g_\n';
	}
	return { read: () => rules, close: () => 0 };
}
EOF
sed -e '/^const uci = cursor();/r fake.uc' -e '/^const bus = connect();/d' \
	-e "s|cursor();|cursor('$d', '$d/delta');|" -e 's/system(/run(/g' \
	-e 's/let fd = popen(/let fd = fakeRules(/' -e 's|/var/lock/ipv6guard.lock|guard.lock|' \
	-e '/^import .*ubus/d' -e 's/sleep(100)/sleep(1)/' "$app/root/usr/libexec/rpcd/ipv6guard" >test.uc
apply() { echo "$1" | ucode test.uc call apply; }
list='{"mode":"list","mac":["02:aa:bb:cc:dd:ee","02:AA:BB:CC:DD:EE"]}'
apply '{"mode":"all","mac":[]}' | grep -q error
apply '{"mode":"list","mac":["01:00:00:00:00:00"]}' | grep -q error
grep -q enabled ipv6guard
FAIL_FW=1 apply "$list" | grep -q error
grep -q local network
FAIL_RA=1 apply "$list" | grep -q error
grep -q local network
apply "$list" | grep -q '"ok": true'
! grep -q local network || exit 1
grep -q 64 network
grep -q server dhcp
test "$(grep -c 'list mac' ipv6guard)" = 1
apply '{"mode":"block","mac":["02:AA:BB:CC:DD:EE"]}' | grep -q '"ok": true'
grep -q local network
grep -q 'list mac' ipv6guard
apply '{"mode":"all","mac":[],"confirm_all":true}' | grep -q '"ok": true'
! grep -q local network || exit 1
! grep -q 'list mac' ipv6guard || exit 1
echo 'IPv6 guard policy tests passed'
