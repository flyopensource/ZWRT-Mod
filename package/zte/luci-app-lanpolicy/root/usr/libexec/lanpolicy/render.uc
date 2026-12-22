'use strict';

import { cursor } from 'uci';
import { writefile } from 'fs';

// Produce only validated data. No config text is evaluated by the shell.
const uci = cursor(ARGV[0]);
const dir = ARGV[1];
const cfg = uci.get_all('lanpolicy', 'main');
if (!cfg)
	die('Missing lanpolicy.main');
if (cfg.enabled != '1')
	exit(0);

function mac(value) {
	if (type(value) != 'string' || length(value) != 17 ||
	    !match(value, /^[0-9a-f][02468ace](:[0-9a-f]{2}){5}$/i) || value == '00:00:00:00:00:00')
		die('Invalid device MAC');
	return lc(value);
}

function subnet(value) {
	let parts = split(value, '/'), bytes = iptoarr(parts[0]), bits = length(bytes) * 8;
	if (!bytes || length(parts) > 2 ||
	    (length(parts) == 2 && (!match(parts[1], /^(0|[1-9][0-9]{0,2})$/) || int(parts[1]) > bits)))
		die('Invalid IP network');
	let mask = length(parts) == 2 ? int(parts[1]) : bits;
	for (let i = 0; i < length(bytes); i++)
		bytes[i] &= 255 << min(8, max(0, 8 * (i + 1) - mask));
	return sprintf('%s daddr %s/%d', bits == 32 ? 'ip' : 'ip6', arrtoip(bytes), mask);
}

function save(name, data) {
	if (writefile(dir + '/' + name, data) != length(data))
		die('Cannot write ' + name);
}

const host = iptoarr(cfg.gateway || '');
if (length(host) != 4 || !host[0] || host[0] == 127 || host[0] >= 224)
	die('Invalid AM40 IPv4 address');
const gateway = arrtoip(host);
const proxy = uniq(map(cfg.proxy || [], mac));
let groups = {}, blocks = [], redirects = [];
uci.foreach('lanpolicy', 'deny', row => {
	if (row.enabled == '0')
		return;
	let device = mac(row.mac);
	let target = trim(row.target || '');
	if (!length(target) || length(target) > 253)
		die('Invalid target');
	if (row.kind == 'domain') {
		target = lc(target);
		for (let label in split(target, '.'))
			if (!match(label, /^[a-z0-9]([a-z0-9-]{0,61}[a-z0-9])?$/))
				die('Invalid DNS label');
		groups[device] ||= [];
		push(groups[device], target);
	}
	else if (row.kind == 'ip') {
		let dest = subnet(target);
		push(blocks, sprintf('ether saddr %s %s counter drop', device, dest));
	}
	else
		die('Invalid rule type');
});

let port = 17500;
for (let device in sort(keys(groups))) {
	if (++port > 17516)
		die('Too many DNS profiles (16 maximum)');
	// Do not contaminate the shared resolver cache. A local-only zone
	// without local records returns NXDOMAIN, including for AAAA/HTTPS.
	let opts = [
		'port=' + port, 'no-resolv', 'no-hosts', 'cache-size=0',
		'server=127.0.0.1#53', 'interface=br-lan', 'bind-dynamic',
		'log-queries', 'log-facility=-', 'pid-file='
	];
	for (let domain in uniq(groups[device]))
		push(opts, 'local=/' + domain + '/');
	save(device + '.conf', join('\n', opts) + '\n');
	push(redirects, sprintf('ether saddr %s meta l4proto { tcp, udp } th dport 53 counter redirect to :%d', device, port));
}

let select = '';
if (length(proxy))
	select = sprintf('ether saddr { %s } counter meta mark set meta mark | 0x400000', join(', ', proxy));

// The active route exists only while AM40 is healthy. With it absent,
// the RPDB continues to main, and the same-LAN SNAT no longer matches.
save('policy.nft', `table inet lanpolicy
delete table inet lanpolicy
table inet lanpolicy {
	chain deny {
		type filter hook forward priority -10; policy accept;
		iifname "br-lan" jump blocked
	}
	chain blocked {
		${join('\n\t\t', blocks)}
	}
	chain dns {
		type nat hook prerouting priority -110; policy accept;
		iifname != "br-lan" return
		${join('\n\t\t', redirects)}
	}
	chain private_dns {
		type filter hook input priority -10; policy accept;
		meta l4proto { tcp, udp } th dport 17501-17516 ct original proto-dst != 53 counter drop
	}
	chain select {
		type filter hook prerouting priority -140; policy accept;
		iifname != "br-lan" return
		meta nfproto != ipv4 return
		ip saddr ${gateway} return
		ip daddr { 0.0.0.0/8, 10.0.0.0/8, 100.64.0.0/10, 127.0.0.0/8, 169.254.0.0/16, 172.16.0.0/12, 192.168.0.0/16, 224.0.0.0/3 } return
		fib daddr type local return
		${select}
	}
	chain symmetric {
		type nat hook postrouting priority 90; policy accept;
		iifname "br-lan" oifname "br-lan" meta mark & 0x400000 != 0 counter masquerade
	}
}
`);
save('gateway', gateway + '\n');
