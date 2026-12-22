'use strict';
'require baseclass';
'require network';
'require rpc';

const status = rpc.declare({ object: 'lanpolicy', method: 'status', expect: { '': {} } });

function valid(mac) {
	return /^[0-9a-f][02468ace](:[0-9a-f]{2}){5}$/i.test(mac) && mac !== '00:00:00:00:00:00';
}

return baseclass.extend({
	load: async function() {
		const [state, hints] = await Promise.all([status(), L.resolveDefault(network.getHostHints(), null)]);
		const devices = new Map(Object.entries(state.bindings || {}));
		for (const [mac, name] of hints?.getMACHints() || []) {
			const key = mac.toUpperCase();
			if (valid(key))
				devices.set(key, { name: hints.getHostnameByMACAddr(key) || devices.get(key)?.name,
					ip: hints.getIPAddrByMACAddr(key) || devices.get(key)?.ip });
		}
		return { state, devices };
	},

	choices: function(option, devices) {
		option.datatype = 'macaddr';
		for (const [mac, d] of devices) {
			if (valid(mac))
				option.value(mac, E('span', {}, [[d.name, d.ip, mac].filter(Boolean).join(' · ')]));
		}
		option.validate = (sid, value) => (Array.isArray(value) ? value : [value]).every(m => !m || valid(m))
			|| _('请输入有效的单播 MAC 地址');
	},

	panel: function(s) {
		const content = [];
		if (s.error)
			content.push(E('p', { class: 'alert-message error' }, [s.error]));
		if (!s.enabled)
			content.push(E('p', {}, _('设备策略未启用。分流和黑名单均由「设备分流管理」总开关控制。')));
		else if (!s.fresh || !s.loaded)
			content.push(E('p', { class: 'alert-message warning' }, _('服务未就绪，请刷新查看状态或检查系统日志。')));
		else
			content.push(E('p', {}, [[
				_('AM40 %s').format(s.gateway),
				s.proxy ? _('代理可用') : _('代理回退到直连'),
				!s.resolver ? _('主 DNS 尚未接入健康检查') : s.dns ? _('DNS 使用 AdGuard Home') : _('DNS 回退到公共上游'),
				_('最近检查 %s').format(new Date(s.checked * 1000).toLocaleTimeString())
			].join(' · ')]));
		return E('div', { class: 'cbi-section' }, [E('h3', {}, _('运行状态')), ...content]);
	}
});
