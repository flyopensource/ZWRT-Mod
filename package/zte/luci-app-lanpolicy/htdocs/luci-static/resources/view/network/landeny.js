'use strict';
'require view';
'require form';
'require lanpolicy';
'require validation';

return view.extend({
	load: function() { return lanpolicy.load(); },
	render: async function({ state, devices }) {
		const map = new form.Map('lanpolicy', _('设备访问黑名单'),
			_('每条规则只对指定 MAC 生效。域名含所有子域名，适用于经过主路由的普通 DNS。IP 规则限制路由转发，不拦截同网段直连。'));
		const s = map.section(form.TableSection, 'deny', _('拦截规则'));
		s.anonymous = true;
		s.addremove = true;
		s.addbtntitle = _('添加拦截规则');
		const enabled = s.option(form.Flag, 'enabled', _('启用'));
		enabled.default = '1';
		enabled.rmempty = false;
		const device = s.option(form.Value, 'mac', _('设备'));
		device.rmempty = false;
		lanpolicy.choices(device, devices);
		const kind = s.option(form.ListValue, 'kind', _('类型'));
		kind.value('domain', _('域名'));
		kind.value('ip', _('IP 或网段'));
		kind.rmempty = false;
		const target = s.option(form.Value, 'target', _('拦截目标'));
		target.rmempty = false;
		target.placeholder = 'ota.example.com';
		target.validate = function(sid, value) {
			if (kind.formvalue(sid) === 'ip') {
				const [addr, bits, ...extra] = value.split('/');
				const limit = validation.parseIPv4(addr) ? 32 : validation.parseIPv6(addr) ? 128 : 0;
				return (limit && !extra.length && (bits == null || (/^(0|[1-9]\d{0,2})$/.test(bits) && +bits <= limit)))
					|| _('请填写 IPv4、IPv6 或 CIDR 网段');
			}
			return (value.length <= 253 && value.split('.').every(label => /^[a-z0-9]([a-z0-9-]{0,61}[a-z0-9])?$/i.test(label)))
				|| _('请填写域名，无需协议、路径或通配符');
		};
		return E('div', {}, [await map.render(), lanpolicy.panel(state),
			E('p', {}, [_('最多为 16 台设备配置域名规则。加密 DNS 或客户端缓存可能绕过域名限制。'), ' ',
				E('a', { href: L.url('admin/network/lanpolicy') }, _('设备分流管理'))]),
			E('div', { class: 'cbi-section' }, [
				E('h3', {}, _('IP 拦截计数（重新应用后清零）')),
				E('pre', {}, [(state.hits || []).join('\n') || '—']),
				E('h3', {}, _('最近的域名拦截')),
				E('pre', {}, [(state.events || []).join('\n') || '—'])
			])]);
	}
});
