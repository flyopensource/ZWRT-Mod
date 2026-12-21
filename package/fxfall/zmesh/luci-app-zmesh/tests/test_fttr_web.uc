'use strict';
/*
 * Host harness for the FTTR slave web address in luci.zmesh.
 * Run by tests/test_fttr_web.sh: the stub has the ubus import replaced by a
 * fake bus (zte.fttr status from the fixture), the lease, ARP and FTTR FDB
 * paths pointed at fixture files, and the helpers exported in global.__t.
 *
 *   ucode tests/test_fttr_web.uc <stub luci.zmesh> <fixture dir>
 */
import { cursor } from 'uci';
import { readfile } from 'fs';

const dir = ARGV[1];
global.system = function() { return 0; };
global.__fake_fttr = json(readfile(`${dir}/fttr_status.json`));

loadfile(ARGV[0])();
const t = global.__t;
let fails = 0;
function check(name, got, want) {
	if (got == want)
		print(`ok   ${name}\n`);
	else {
		print(`FAIL ${name}: got ${got} want ${want}\n`);
		fails++;
	}
}

/* MAC derivation as macaddr_setbit_la(macaddr_add(mac, 8)) */
check('la_add', t.fttr_mac_la_add('00:00:5e:00:53:10', 8), '02:00:5e:00:53:18');
check('la_add carry', t.fttr_mac_la_add('00:00:5e:ff:ff:fc', 8), '02:00:5e:00:00:04');
check('la_add invalid', t.fttr_mac_la_add('zz', 8), '');

/* Management VLAN of the fixture uci (custom subnet, LAN access on) */
const uci = cursor(`${dir}/config`);
const mg = t.fttr_mgmt_net(uci);
check('mgmt reachable', mg.reachable, true);
check('mgmt net', mg.net, (198 << 24) | (51 << 16) | (100 << 8));

const maps = t.fttr_read_web_maps();
const st = global.__fake_fttr;
const by_sn = {};
for (let o in st.onus)
	by_sn[o.sn] = o;

/* ZWRT slave, LAN address only in ARP (no lease), zmeshd down */
let w = t.fttr_onu_web(by_sn.TSTA00000001, maps, mg);
check('arp-only ip', w.ip, '192.0.2.47');
check('arp-only source', w.source, 'lan');
check('arp-only path', w.path, '/cgi-bin/luci/');
check('arp-only zwrt', w.zwrt, true);

/* ZWRT slave whose br-lan MAC was changed: lease found by DUID-LL */
w = t.fttr_onu_web(by_sn.TSTA00000002, maps, mg);
check('duid ip', w.ip, '192.0.2.66');
check('duid source', w.source, 'lan-duid');

/* ZWRT slave with no LAN address: management lease (LAN may reach it) */
w = t.fttr_onu_web(by_sn.TSTA00000003, maps, mg);
check('mgmt ip', w.ip, '198.51.100.30');
check('mgmt source', w.source, 'mgmt');

/* br-lan MAC in ARP but not in the FTTR FDB (copper-learned / aged) */
w = t.fttr_onu_web(by_sn.TSTA00000006, maps, mg);
check('no-fdb ip', w.ip, '192.0.2.78');

/* Same with LAN access off: no link */
w = t.fttr_onu_web(by_sn.TSTA00000003, maps, { reachable: false, net: mg.net, mask: mg.mask });
check('mgmt unreachable', w.ip, '');

/* Stock slave: the lease behind its ONU whose hostname holds the model */
w = t.fttr_onu_web(by_sn.TSTB00000004, maps, mg);
check('stock ip', w.ip, '192.0.2.34');
check('stock path', w.path, '/');
check('stock source', w.source, 'stock-lan');

/* Hostile values from the daemon never come out as an address */
w = t.fttr_onu_web(by_sn.TSTA00000005, maps, mg);
check('hostile ip', w.ip, '');
check('non-object', t.fttr_onu_web(null, maps, mg).ip, '');

/* Whole topology, zmeshd down: OMCI rows carry the address */
uci.load('zmesh');
const g = uci.get_all('zmesh', 'global') || {};
let topo = t.build_topology_nodes(uci, g, {}, [], 'disabled', []);
const rows = {};
for (let n in topo.nodes)
	if (n.fttr_sn)
		rows[n.fttr_sn] = n;
check('row arp-only ip', rows.TSTA00000001?.ip, '192.0.2.47');
check('row arp-only proto', rows.TSTA00000001?.proto, 'fttr-omci');
check('row arp-only zwrt', rows.TSTA00000001?.fttr_zwrt, true);
check('row stock ip', rows.TSTB00000004?.ip, '192.0.2.34');
check('row stock zwrt', rows.TSTB00000004?.fttr_zwrt, false);
check('row hostile ip', rows.TSTA00000005?.ip, '');

/* zmeshd up: an agent with no reported IP merges by its br-lan AL MAC and
 * gets the LAN address; one with a reported IP keeps it
 */
const raw = [
	{ node_id: '02:00:5e:00:53:18', al_mac: '02:00:5e:00:53:18', proto_id: 'zmesh-ext', role: 'agent', online: true, ip: '' },
	{ node_id: '02:00:5e:00:53:28', al_mac: '02:00:5e:00:53:28', proto_id: 'zmesh-ext', role: 'agent', online: true, ip: '192.0.2.99', gpon_sn: 'TSTA00000002' },
	{ node_id: '02:00:5e:00:53:88', al_mac: '02:00:5e:00:53:88', proto_id: 'zmesh-ext', role: 'agent', online: true, ip: '', gpon_sn: 'TSTA00000003' },
	/* wired Lite slave, no ONU: address by its AL MAC (ARP only) */
	{ node_id: '02:00:5e:00:53:60', al_mac: '02:00:5e:00:53:60', proto_id: 'zmesh-ext', role: 'agent', online: true, ip: '' }
];
topo = t.build_topology_nodes(uci, g, {}, raw, 'disabled', []);
const nodes = {};
for (let n in topo.nodes)
	nodes[n.node_id] = n;
check('merged by br mac', nodes['02:00:5e:00:53:18']?.fttr_sn, 'TSTA00000001');
check('merged ip', nodes['02:00:5e:00:53:18']?.ip, '192.0.2.47');
check('merged zwrt', nodes['02:00:5e:00:53:18']?.fttr_zwrt, true);
check('agent ip kept', nodes['02:00:5e:00:53:28']?.ip, '192.0.2.99');
/* Merged by SN, AL MAC with no lease or ARP: the ONU's own address */
check('merged fallback ip', nodes['02:00:5e:00:53:88']?.ip, '198.51.100.30');
check('merged fallback source', nodes['02:00:5e:00:53:88']?.ip_source, 'mgmt');
check('wired ip', nodes['02:00:5e:00:53:60']?.ip, '192.0.2.80');
check('wired not merged', nodes['02:00:5e:00:53:60']?.fttr_merged, null);
check('no omci duplicate', rows.TSTA00000001 != null && !length(filter(topo.nodes, (n) => n.node_id == 'fttr-tsta00000001')), true);

print(fails ? `FAILED ${fails}\n` : 'ALL OK\n');
exit(fails ? 1 : 0);
