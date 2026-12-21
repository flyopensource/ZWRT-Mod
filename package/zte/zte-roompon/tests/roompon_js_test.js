// Loads roompon.js with stubbed LuCI classes; checks slaveCall and resultBody.
// Run: node package/zte/zte-roompon/tests/roompon_js_test.js package/zte/luci-app-zte-roompon/htdocs/luci-static/resources/view/zte-fttr/roompon.js
const fs = require('fs');
const src = fs.readFileSync(process.argv[2], 'utf8');
let fails = 0;
const check = (c, w) => { console.log((c ? 'PASS ' : 'FAIL ') + w); if (!c) fails++; };
const seen = [];
const L = { env: {} };
const rpc = { declare(o) { return function(...a) { seen.push({ method: o.method, nobatch: o.nobatch, tmo: (L.env.rpctimeout ?? 20), args: a }); return Promise.resolve({}); }; } };
const E = (tag, attr, kids) => ({ tag, attr, kids });
const view = { extend: o => o };
const ui = { hideModal() {} };
const mod = new Function('view', 'dom', 'form', 'poll', 'rpc', 'ui', 'L', 'E', '_', src)(view, {}, {}, {}, rpc, ui, L, E, s => s);
// The declared calls live in module scope; reach them through the view's code paths
// by calling resultBody, and through a re-eval that exposes the vars.
new Function('view', 'dom', 'form', 'poll', 'rpc', 'ui', 'L', 'E', '_',
	src.replace(/return view\.extend\(/, 'globalThis.__x = { callClients, callStatus, callRadio, callUpgrade, uplinkRow }; return view.extend('))(view, {}, {}, {}, rpc, ui, L, E, s => s);
const exp = globalThis.__x;
seen.length = 0;
exp.callStatus();
exp.callClients('aa:bb:cc:dd:ee:ff');
exp.callRadio('aa:bb:cc:dd:ee:ff', 'ALL');
check(seen[0].tmo === 20 && !seen[0].nobatch, 'status keeps the default 20 s, batched');
check(seen[1].method === 'clients' && seen[1].tmo === 30 && seen[1].nobatch === true &&
	seen[1].args[0] === 'aa:bb:cc:dd:ee:ff', 'clients: 30 s, nobatch, args passed');
check(seen[2].method === 'radio' && seen[2].tmo === 30 && seen[2].args[1] === 'ALL', 'radio: 30 s');
check(L.env.rpctimeout === undefined, 'L.env.rpctimeout restored after the call');
L.env.rpctimeout = 60;
exp.callUpgrade('m', '/tmp/x', true, 'upgrade');
check(seen[3].tmo === 60 && L.env.rpctimeout === 60, 'a larger configured timeout is kept');
const flat = o => JSON.stringify(o);
const body = flat(mod.resultBody({ ok: true, via: 'zscp', cmd: 'GET_EX_STA_INFO', mf_partial: true,
	mf_partial_list: [{ MAC: 'A1' }], mf: { error: 'x' }, response: { result: {} } }));
check(body.includes('MF 只返回了部分终端列表（1 个）') && body.includes('MF 返回的部分终端列表') &&
	body.includes('MAC') && body.includes('A1'), 'resultBody shows mf_partial and the MF partial list');
const body2 = flat(mod.resultBody({ ok: false, via: 'mf', partial: true, error: 'e', response: {} }));
check(body2.includes('MF 只返回了部分终端列表。'), 'resultBody shows partial (no fallback)');
const body3 = flat(mod.resultBody({ ok: true, via: 'mf', response: {} }));
check(!body3.includes('部分终端列表'), 'no partial note on a full answer');
const up = flat(exp.uplinkRow({ reason: 'RECEIVE_OPTICAL_POWER', power: '-23.10',
	threshold: '-22.00-0.00', time: 1, count: 2 }));
check(up.includes('收光功率') && up.includes('-23.10 dBm') && up.includes('-22.00-0.00') &&
	up.includes('共 2 次'), 'uplinkRow: RX reason, power, alarm range, count');
const up2 = flat(exp.uplinkRow({ reason: 'ODD', count: 1 }));
check(up2.includes('ODD') && !up2.includes('共'), 'uplinkRow: unknown reason shown raw, no count for 1');

// Slave-supplied text must never reach E() as a scalar (LuCI sets innerHTML
// for those). Render the list, the details dialog and the result views with
// a marker in every slave field and look for it in a scalar child.
const X = '<img src=x onerror=alert(1)>';
const leaks = [];
const walk = (n, where) => {
	if (Array.isArray(n)) { n.forEach(c => walk(c, where)); return; }
	if (!n || typeof n !== 'object') return;
	if (typeof n.kids === 'string' && n.kids.includes(X)) leaks.push(where + ': <' + n.tag + '> ' + n.kids);
	walk(n.kids, where);
};
const modals = [];
const ui2 = { hideModal() {}, showModal(t, kids) { modals.push(kids); }, addNotification(t, kids) { modals.push(kids); } };
const hostileInfo = {
	ip: X, registered: true, mf: true, zscp: true, region_code: X,
	report: { DeviceType: X, Manufacturer: X, SN: X, HardwareVersion: X, SoftwareVersion: X,
		UpLinkType: X, SupportedUniPorts: X },
	sfu_info: { CpuPercent: X, MemPercent: X },
	stations: { [X]: { Interface: X, PowerLevel: X, downLinkNegotiationRate: X, upLinkNegotiationRate: X } },
	alarms_active: [ { eventName: X, parameters: { a: X } } ],
	uplink_pon: { r: { reason: X, power: X, threshold: X, time: 1, count: 2 } },
	alarms: [ { time: 1, event: 30, eventName: X, body: X } ],
	perf: { [X]: { time: 1, len: X, gpb_hex: X } },
	upgrade: { state: X, time: 1, result: X, status: X, message: X }
};
const rpc2 = { declare(o) { return function() {
	return Promise.resolve(o.method === 'info' ? hostileInfo :
		{ ok: false, via: X, error: X, mf: { error: X }, response: { r: X }, mf_partial: true,
		  mf_partial_list: [ X ] });
}; } };
const mod2 = new Function('view', 'dom', 'form', 'poll', 'rpc', 'ui', 'L', 'E', '_', src)(view, {}, {}, {}, rpc2, ui2, L, E, s => s);
walk(mod2.renderTable([ { mac: 'aa:bb:cc:dd:ee:ff', DeviceType: X, SN: X, SoftwareVersion: X, ip: X,
	registered: true, online: true, mf: true, alarms_active: 1 } ],
	{ onus: [ { sn: X, onu_id: 1, state: X } ] }, {}, null), 'renderTable');
walk(mod2.resultBody({ ok: false, via: X, error: X, mf: { error: X }, response: { r: X },
	mf_partial: true, mf_partial_list: [ X ] }), 'resultBody');
walk(mod2.resultBody({ ok: false, via: X, error: X, maybe_done: true }), 'resultBody (no answer)');
walk(exp.uplinkRow({ reason: X, power: X, threshold: X, time: 1, count: 2 }), 'uplinkRow');
mod2.openDetails({ mac: 'aa:bb:cc:dd:ee:ff' }, { allow_mf_set: true });
mod2.showResult('t', rpc2.declare({ method: 'x' })());
setTimeout(() => {
	modals.forEach((m, i) => walk(m, 'modal ' + i));
	check(modals.length >= 3, 'details and result dialogs rendered (' + modals.length + ')');
	check(leaks.length === 0, 'no slave-supplied text set as HTML' +
		(leaks.length ? ':\n  ' + leaks.join('\n  ') : ''));
	console.log(fails + ' failure(s)');
	process.exit(fails ? 1 : 0);
}, 50);
