'use strict';
'require view';
'require form';
'require network';
'require uci';

function validMAC(mac) {
	return /^[0-9a-f][02468ace](:[0-9a-f]{2}){5}$/i.test(mac) && mac !== '00:00:00:00:00:00';
}

return view.extend({
	load: function() {
		return Promise.all([
			L.resolveDefault(network.getHostHints(), null),
			uci.load('network'),
			uci.load('dhcp')
		]);
	},

	render: function(data) {
		const m = new form.Map('ipv6guard', _('IPv6 设备白名单'),
			_('启用后，只有名单内的设备会收到 LAN 的单播 RA，并可通过本机转发 IPv6 单播流量。LAN 的 DHCPv6 服务将暂停，IPv4 不受影响。'));
		const s = m.section(form.NamedSection, 'lan', 'policy', _('局域网 (LAN)'));
		const pool = uci.sections('dhcp', 'dhcp').find(p => p.interface === 'lan');
		const classes = L.toArray(uci.get('network', 'lan', 'ip6class'));
		const tips = [];
		if (pool?.ra !== 'server')
			tips.push(_('请先将 LAN 的 RA 服务设置为服务器模式。'));
		if (classes.length && classes.every(c => c === 'local'))
			tips.push(_('LAN 当前只分配本地前缀。请先启用白名单并应用，确认规则生效后再允许 LAN 使用上游委派的前缀。'));
		if (!uci.get('network', 'lan', 'ip6assign'))
			tips.push(_('LAN 尚未设置 IPv6 分配长度，请检查上游前缀委派和 LAN 设置。'));
		if (tips.length)
			s.description = tips.join(' ');

		const enabled = s.option(form.Flag, 'enabled', _('启用白名单'),
			_('名单为空时将禁止所有 LAN 设备经本机转发 IPv6 单播流量。关闭后恢复原有的 RA、DHCPv6 和转发策略。'));
		enabled.rmempty = false;

		const macs = s.option(form.DynamicList, 'mac', _('允许的设备'),
			_('选择已发现的设备或输入单播 MAC 地址。设备更换随机 MAC 后需要重新添加。'));
		macs.placeholder = '02:11:22:33:44:55';
		macs.validate = function(section, value) {
			return !value || validMAC(value) || _('请输入有效的单播 MAC 地址。');
		};
		macs.write = function(section, values) {
			uci.set('ipv6guard', section, 'mac', Array.from(new Set(values.map(v => v.toUpperCase()))));
		};
		for (const [mac, hint] of data[0]?.getMACHints() || []) {
			if (validMAC(mac))
				macs.value(mac.toUpperCase(), hint ? E('span', {}, [mac + ' (' + hint + ')']) : mac);
		}
		return m.render();
	}
});
