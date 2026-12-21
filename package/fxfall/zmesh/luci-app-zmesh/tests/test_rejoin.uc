'use strict';
/*
 * Host harness for luci.zmesh rejoin / save_quick after an FTTR unbind,
 * and the local unbind of a unit that is no FTTR slave.
 * Run by tests/test_rejoin.sh inside a private mount namespace whose
 * /etc/config is a scratch copy; system() is recorded, not executed.
 *
 *   ucode tests/test_rejoin.uc <luci.zmesh without the ubus import> <case> [payload]
 */
import { cursor } from 'uci';

global.calls = [];
global.system = function(c) { push(global.calls, c); return 0; };
global.sleep = function() {};

const m = loadfile(ARGV[0])()['luci.zmesh'];
const kase = ARGV[1];
let r;
if (kase == 'rejoin')
	r = m.rejoin.call({ args: {} });
else if (kase == 'unbind')
	r = m.mesh_action.call({ args: { payload: { cmd: 'unbind' } } });
else
	r = m.save_quick.call({ args: { payload: json(ARGV[2]) } });

const c = cursor();
c.load('zmesh');
const g = c.get_all('zmesh', 'global');
print(sprintf('%J\n', {
	reply: r,
	role: g.role,
	onboard_state: g.onboard_state,
	enabled: g.enabled,
	user_disabled: g.user_disabled,
	unbound_role: g.unbound_role,
	controller_id: g.controller_id,
	agent_kicked: length(filter(global.calls, (x) => index(x, 'kill -USR1') >= 0)) > 0,
	agent_started: length(filter(global.calls, (x) => index(x, '/etc/init.d/zmesh-agent start') >= 0)) > 0,
	wifi_default_names: length(filter(global.calls, (x) => index(x, '/usr/libexec/zmesh/wifi-default-names') >= 0)) > 0,
	zmeshd_restarted: length(filter(global.calls, (x) => index(x, '/etc/init.d/zmeshd restart') >= 0)) > 0,
	zmeshd_disabled: length(filter(global.calls, (x) => index(x, '/etc/init.d/zmeshd disable') >= 0)) > 0
}));
