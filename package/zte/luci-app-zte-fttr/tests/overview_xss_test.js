// Loads overview.js with stubbed LuCI classes and opens the ONU details modal
// with a hostile name; no part of it may reach innerHTML.
// Run: node package/zte/luci-app-zte-fttr/tests/overview_xss_test.js package/zte/luci-app-zte-fttr/htdocs/luci-static/resources/view/zte-fttr/overview.js
const fs = require('fs');
const src = fs.readFileSync(process.argv[2], 'utf8');
let fails = 0;
const check = (c, w) => { console.log((c ? 'PASS ' : 'FAIL ') + w); if (!c) fails++; };

// Like LuCI dom.append(): an array becomes text nodes, a scalar goes to innerHTML
const isNode = x => x && typeof x === 'object' && x.__node;
function append(node, kids) {
	if (Array.isArray(kids))
		kids.forEach(k => { if (isNode(k)) node.kids.push(k); else if (k != null) node.kids.push({ __node: true, text: `${k}`, kids: [] }); });
	else if (isNode(kids))
		node.kids.push(kids);
	else if (kids != null)
		node.html = `${kids}`;
}
const E = (tag, attr, kids) => { const n = { __node: true, tag, attr, kids: [] }; append(n, kids); return n; };
const htmlSinks = (n, out = []) => { if (n.html != null) out.push(n.html); (n.kids || []).forEach(k => htmlSinks(k, out)); return out; };
const texts = (n, out = []) => { if (n.text != null) out.push(n.text); (n.kids || []).forEach(k => texts(k, out)); return out; };

let modal = null;
const ui = { showModal(title, children) { modal = E('div', {}, null); modal.kids.push(E('h4', {}, title)); append(modal, children); return modal; }, hideModal() {} };
const api = {
	ensureCss() {}, fmtDbm: v => String(v), opticalFixMark: () => '', fmtUptime: s => String(s),
	onuWebUrl: () => '',
	confirmModal() {}, saveOnu: () => Promise.resolve({}), oltAction: () => Promise.resolve({})
};
const view = { extend: o => o };
const mod = new Function('view', 'dom', 'poll', 'ui', 'api', 'E', src)(view, {}, {}, ui, api, E);

const evil = '<img src=x onerror=alert(1)>';
mod.openOnuModal({ sn: 'ZTEG00000001', display_name: evil, alias: evil, model: evil, onu_id: 1,
	online: true, uptime_s: 5, unis: [] }, {});
check(modal !== null, 'modal opened');
const sinks = htmlSinks(modal).filter(h => h.includes('<'));
check(sinks.length === 0, 'no hostile name reaches innerHTML' + (sinks.length ? ': ' + JSON.stringify(sinks) : ''));
check(texts(modal.kids[0]).some(t => t.includes(evil)), 'title shows the name as text');

modal = null;
mod.openOnuModal({ sn: 'ZTEG00000002', onu_id: -1, unis: [] }, {});
check(texts(modal.kids[0]).some(t => t.includes('ZTEG00000002')), 'title falls back to the SN');
console.log(fails + ' failure(s)');
process.exit(fails ? 1 : 0);
