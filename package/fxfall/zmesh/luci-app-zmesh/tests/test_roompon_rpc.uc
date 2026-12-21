'use strict';
/*
 * Host harness for the luci.zmesh RoomPON methods (roompon_query,
 * roompon_call, roompon_result) against a fake zmesh-ctl. Run by
 * tests/test_roompon_rpc.sh.
 *
 *   ucode tests/test_roompon_rpc.uc <luci.zmesh stub> <dir>
 */
import { readfile, writefile } from 'fs';

const m = loadfile(ARGV[0])()['luci.zmesh'];
const D = ARGV[1];
let fails = 0;

function check(c, what) {
	print((c ? 'ok    ' : 'FAIL  ') + what + '\n');
	if (!c) fails++;
}

function last_args() {
	return trim(readfile(D + '/ctl.args') || '');
}

/* the JSON zmesh-ctl got after "mod-call zte_oem" */
function last_params() {
	const a = last_args();
	const i = index(a, 'mod-call zte_oem ');
	return i < 0 ? null : json(substr(a, i + 17));
}

function reply(txt) {
	writefile(D + '/ctl.reply', txt);
}

reply('{"jsonrpc":"2.0","result":{"status":0,"data":{"listening":true}}}');
let r = m.roompon_query.call({ args: { op: 'status' } });
check(r.status == 0 && r.data.listening == true, 'query status: answer passed on');
check(last_params()?.op == 'status' && length(last_params()) == 1, 'query status: zmesh-ctl mod-call zte_oem {op}');

r = m.roompon_query.call({ args: { op: 'reboot', args: { mac: 'x', confirm: 'reboot' } } });
check(r.status == 3, 'query: a write op is refused (read ACL)');
r = m.roompon_call.call({ args: { op: 'status' } });
check(r.status == 3, 'call: only the slave ops');
r = m.roompon_call.call({ args: { op: 'nosuch' } });
check(r.status == 3, 'call: unknown op refused');
r = m.roompon_call.call({ args: { op: 'reset', args: { mac: 'x', confirm: 'reset' } } });
check(r.status == 3, 'call: reset (factory reset) not offered to LuCI');
r = m.roompon_call.call({ args: { op: 'push', args: { mac: 'x' } } });
check(r.status == 3, 'call: push (raw frames) not offered to LuCI');

reply('{"jsonrpc":"2.0","result":{"status":0,"ticket":5}}');
r = m.roompon_call.call({ args: { op: 'clients', args: { mac: 'aa:bb:cc:dd:ee:ff', op: 'reboot' } } });
check(r.ticket == 5, 'call clients: ticket passed on');
let a = last_params();
check(a.op == 'clients' && a.mac == 'aa:bb:cc:dd:ee:ff', 'call: args go along, op cannot be overridden');

reply('{"jsonrpc":"2.0","result":{"status":0,"pending":true}}');
r = m.roompon_result.call({ args: { ticket: 5 } });
check(r.pending == true && last_params()?.op == 'result' && last_params()?.ticket == 5, 'result: ticket asked for');
r = m.roompon_result.call({ args: {} });
check(r.status == 2, 'result without a ticket refused');

writefile(D + '/rp/1.json', '{"big":"x"}');
reply(sprintf('{"jsonrpc":"2.0","result":{"status":0,"file":"%s/rp/1.json"}}', D));
r = m.roompon_result.call({ args: { ticket: 6 } });
check(r.status == 0 && r.data.big == 'x' && readfile(D + '/rp/1.json') == null,
	'big answer read from its file, the file removed');
reply(sprintf('{"jsonrpc":"2.0","result":{"status":0,"file":"%s/rp/../ctl.reply"}}', D));
r = m.roompon_result.call({ args: { ticket: 6 } });
check(r.status == 9 && r.data == null, 'answer file outside the RoomPON dir refused');
reply('{"jsonrpc":"2.0","error":{"code":-32601,"message":"no such module"}}');
r = m.roompon_query.call({ args: { op: 'list' } });
check(r.status == 9 && r.error == 'no such module', 'zmeshd error passed on as status 9');
reply('{"jsonrpc":"2.0","error":{"code":-32002,"message":"management-only mode (Mesh off)"}}');
r = m.get_dashboard.call({ args: {} });
check(r.service_running == false, 'dashboard: a management-only zmeshd is not a running Mesh');

print(fails + ' failure(s)\n');
exit(fails ? 1 : 0);
