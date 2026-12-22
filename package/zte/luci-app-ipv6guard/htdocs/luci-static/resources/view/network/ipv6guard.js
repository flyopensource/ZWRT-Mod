'use strict';
'require view';
'require network';
'require rpc';
'require ui';

const status = rpc.declare({ object: 'ipv6guard', method: 'status', expect: { '': {} } });
const apply = rpc.declare({
	object: 'ipv6guard', method: 'apply', params: ['mode', 'mac', 'confirm_all'],
	expect: { '': {} }, timeout: 15000
});
const modes = { block: _('全部禁止'), list: _('仅允许白名单设备'), all: _('全部允许') };

function validMAC(mac) {
	return /^[0-9a-f][02468ace](:[0-9a-f]{2}){5}$/i.test(mac) && mac !== '00:00:00:00:00:00';
}

function readState() {
	return Promise.all([status(), L.resolveDefault(network.getHostHints(), null)]);
}

return view.extend({
	load: readState,
	handleSave: null,
	handleSaveApply: null,
	handleReset: null,

	render: function(data) {
		let [state, hints] = data;
		const selected = new Set(state.mac || []);
		const mode = E('select', { class: 'cbi-input-select', 'aria-label': _('IPv6 分配模式') },
			Object.keys(modes).map(key => E('option', { value: key }, modes[key])));
		mode.value = modes[state.mode] ? state.mode : 'list';
		const summary = E('div', { class: 'cbi-section' });
		const count = E('p');
		const rows = E('tbody');
		const input = E('input', { type: 'text', placeholder: '02:11:22:33:44:55',
			maxlength: 17, 'aria-label': _('手动输入 MAC 地址') });
		const panel = E('div');
		const refresh = E('button', { class: 'btn cbi-button' }, _('刷新状态和设备'));
		const save = E('button', { class: 'btn cbi-button cbi-button-apply' }, _('保存并应用'));
		const add = E('button', { class: 'btn cbi-button' }, _('添加设备'));

		function updateCount() {
			count.textContent = mode.value == 'list'
				? (selected.size ? _('已选择 %d 台设备').format(selected.size) : _('名单为空，应用后将禁止全部设备。'))
				: _('此模式下名单不生效，已选设备将保留。');
		}

		function draw() {
			const active = modes[state.mode] || _('未接管，沿用原网络设置');
			const pd = (state.pd || []).map(n => '/' + n).join('、');
			summary.replaceChildren(
				E('h3', {}, _('当前运行状态')),
				E('p', {}, _('当前模式：%s').format(active)),
				E('p', {}, [
					state.wan ? _('WAN 已连接') : _('WAN 未连接'),
					pd ? _('已获取前缀 %s').format(pd) : _('未获取公网前缀'),
					state.lan_public ? _('LAN 有公网前缀') : _('LAN 暂无公网前缀')
				].join(' · ')),
				E('p', {}, [
					state.ra ? _('RA 服务正常') : _('RA 服务未就绪或名单不一致'),
					state.firewall ? (state.mode == 'list' || state.mode == 'block' ? _('防火墙限制已生效') : _('未启用白名单过滤'))
						: _('防火墙规则与配置不一致')
				].join(' · ')));
			if (!state.supported)
				summary.append(E('p', { class: 'alert-message warning' }, _('未检测到配套的 odhcpd，请核对三个软件包并重启 odhcpd。')));
			save.disabled = !state.supported || !L.hasViewPermission();
			const devices = new Map();
			for (const [mac, hint] of hints?.getMACHints() || [])
				if (validMAC(mac))
					devices.set(mac.toUpperCase(), hint || '—');
			rows.replaceChildren();
			for (const mac of new Set([...selected, ...devices.keys(), ...(state.mac || [])])) {
				const client = state.clients?.[mac];
				const box = E('input', { type: 'checkbox', 'aria-label': mac });
				box.checked = selected.has(mac);
				box.disabled = mode.value != 'list';
				box.onchange = () => {
					if (box.checked) selected.add(mac);
					else selected.delete(mac);
					updateCount();
				};
				const result = client ? (client.sent ? _('已发送 RA') : client.address ? _('等待通告') : _('等待设备重连'))
					: state.mode == 'all' ? _('按 LAN 设置') : state.mode == 'unmanaged' ? _('未接管') : _('未授权');
				rows.append(E('tr', { class: 'tr' }, [devices.get(mac) || '—', mac,
					client?.address || '—', result, box].map(v => E('td', { class: 'td' }, [v]))));
			}
			updateCount();
			input.disabled = add.disabled = mode.value != 'list';
		}

		mode.onchange = draw;
		add.onclick = () => {
			const mac = input.value.trim().toUpperCase();
			if (!validMAC(mac))
				return ui.addNotification(null, E('p', {}, _('请输入有效的单播 MAC 地址。')), 'warning');
			selected.add(mac);
			input.value = '';
			draw();
		};

		async function sync(write) {
			if (write && input.value.trim() && mode.value == 'list')
				return ui.addNotification(null, E('p', {}, _('请先点击添加设备，或清空输入框。')), 'warning');
			if (write && mode.value == 'all' && !window.confirm(_('将允许所有 LAN 设备获取公网 IPv6 并按原防火墙策略上网。确认全部允许？')))
				return;
			if (write && mode.value == 'list' && !selected.size && !window.confirm(_('白名单为空，全部设备都将被禁止。确认应用？')))
				return;
			panel.inert = true;
			try {
				if (write) {
					const result = await apply(mode.value, [...selected], mode.value == 'all');
					if (!result.ok)
						throw new Error(result.error || _('应用失败'));
				}
				await L.resolveDefault(network.flushCache(), null);
				[state, hints] = await readState();
				if (write)
					ui.addNotification(null, E('p', {}, _('设置已提交。前缀分配可能需要一些时间，请稍后刷新状态。')), 'info');
			}
			catch (err) {
				ui.addNotification(null, E('p', {}, String(err)), 'error');
				state = await L.resolveDefault(status(), state);
			}
			finally {
				panel.inert = false;
				draw();
			}
		}
		refresh.onclick = () => sync(false);
		save.onclick = () => sync(true);
		draw();
		panel.append(E('h2', {}, _('IPv6 设备白名单')), summary,
			E('div', { class: 'cbi-section' }, [
				E('h3', {}, _('IPv6 分配模式')), mode, count,
				E('p', {}, _('保存后自动配置 LAN 通告和前缀。限制模式暂停 LAN DHCPv6，限制所有跨接口 IPv6 单播转发，包括 VPN。IPv4 不受影响。')),
				E('p', {}, _('列表包含已发现和手动登记的设备。已发送 RA 只表示路由器发出通告。设备更换随机 MAC 后需要重新登记。')),
				E('div', { style: 'overflow-x:auto' }, E('table', { class: 'table' }, [
					E('thead', {}, E('tr', { class: 'tr' }, [_('设备名称或地址'), _('MAC 地址'), _('链路本地地址'), _('当前状态'), _('允许')]
						.map(label => E('th', { class: 'th' }, label)))), rows
				])),
				E('div', { class: 'cbi-value' }, [input, ' ', add])
			]), E('div', { class: 'cbi-page-actions' }, [refresh, ' ', save]));
		return panel;
	}
});
