// ui.showModal() and E() put a string in as HTML, an array as text. Titles,
// and one-line E() texts that name a peer (DHCP, 1905, RoomPON), must be
// arrays.
// Run: node package/fxfall/zmesh/luci-app-zmesh/tests/modal_title_test.js
const fs = require('fs');
const path = require('path');
const dir = path.join(__dirname, '..', 'htdocs', 'luci-static', 'resources');
let fails = 0, n = 0;
for (const f of [ 'zmesh/api.js', 'view/zmesh/nodes.js', 'view/zmesh/overview.js' ]) {
	fs.readFileSync(path.join(dir, f), 'utf8').split('\n').forEach((l, i) => {
		const e = l.match(/\bE\('\w+', \{[^{}]*\}, (?!\[|E\()(.*)$/);
		if (e && !e[1].startsWith('function') &&
		    /^[^\[{]*_\(.*\+ ?\(?(node|c|ra|nb|d|r)\.(alias|hostname|model|vendor|port|hint|pair_conflict_mac|channel|htmode)\b/.test(e[1].replace(/'([^'\\]|\\.)*'/g, "''"))) {
			console.log(`FAIL ${f}:${i + 1}: peer text built as a string`);
			fails++;
		}
		const m = l.match(/ui\.showModal\((.*)$/);
		if (!m)
			return;
		n++;
		if (!m[1].startsWith('[') && m[1].includes(' + ')) {
			console.log(`FAIL ${f}:${i + 1}: title built as a string`);
			fails++;
		}
	});
}
if (!n)
	fails++;
console.log(`${fails ? 'FAIL' : 'PASS'} modal titles: ${n} checked`);
process.exit(fails ? 1 : 0);
