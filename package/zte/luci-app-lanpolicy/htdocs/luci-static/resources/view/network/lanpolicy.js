'use strict';
'require view';
'require form';
'require lanpolicy';
'require uci';

return view.extend({
	load: function() {
		return Promise.all([lanpolicy.load(), uci.load('lanpolicy')]);
	},
	render: async function([data]) {
		const { state, devices } = data;
		const map = new form.Map('lanpolicy', _('设备分流管理'),
			_('所有设备使用主路由作为网关。只将所选设备的外网 IPv4 流量交给 AM40，内网仍然直连。代理异常时自动回退。'));
		const s = map.section(form.NamedSection, 'main', 'settings', _('分流和黑名单'));
		const enable = s.option(form.Flag, 'enabled', _('启用设备策略'));
		enable.rmempty = false;
		const gateway = s.option(form.Value, 'gateway', _('AM40 的 LAN 地址'),
			_('每 15 秒检查一次 DNS 和代理，连续两次一致才切换。请先固定 AM40 地址并配置主 DNS。'));
		gateway.datatype = 'ip4addr("nomask")';
		gateway.rmempty = false;
		const proxy = s.option(form.DynamicList, 'proxy', _('代理设备'),
			_('从已发现或固定绑定的设备中选择，也可以手动输入 MAC。没有选择的设备默认直连。'));
		lanpolicy.choices(proxy, devices);
		const selected = new Set(L.toArray(uci.get('lanpolicy', 'main', 'proxy')).map(m => m.toUpperCase()));
		const v6 = state.ipv6 || {};
		const allowed = new Set(L.toArray(v6.mac).map(m => m.toUpperCase()));
		const count = {};
		for (const rule of uci.sections('lanpolicy', 'deny')) {
			const key = rule.mac?.toUpperCase();
			if (key && rule.enabled !== '0') count[key] = (count[key] || 0) + 1;
		}
		const rows = [];
		for (const mac of new Set([...selected, ...devices.keys(), ...Object.keys(count)])) {
			const d = devices.get(mac);
			const via = selected.has(mac) && d?.ip !== state.gateway;
			const ipv6 = v6.mode === 'all' || ((v6.mode === 'list' || (!v6.mode && v6.enabled === '1')) && allowed.has(mac));
			const mode = !v6.mode && v6.enabled !== '1' ? _('未接管') : ipv6 ? _('允许') : _('禁止');
			rows.push(E('tr', { class: 'tr' }, [d?.name || '—', d?.ip || '—', mac, via ? _('AM40') : _('直连'),
				mode, count[mac] || 0].map(x => E('td', { class: 'td' }, [String(x)]))));
		}
		return E('div', {}, [await map.render(), lanpolicy.panel(state),
			E('div', { class: 'cbi-section' }, [
				E('h3', {}, _('已配置的设备策略')),
				E('p', {}, _('表格显示配置。代理仅覆盖 IPv4，允许公网 IPv6 的设备可能绕过代理。')),
				E('p', {}, [E('a', { href: L.url('admin/network/ipv6guard') }, _('IPv6 设备白名单')), ' · ',
					E('a', { href: L.url('admin/network/landeny') }, _('设备访问黑名单'))]),
				E('div', { style: 'overflow-x:auto' }, E('table', { class: 'table' }, [
					E('tr', { class: 'tr' }, [_('设备'), 'IPv4', 'MAC', _('外网 IPv4'), 'IPv6', _('黑名单')].map(x => E('th', { class: 'th' }, x))),
					...rows
				]))
			])]);
	}
});
