'use strict';
'require view';
'require dom';
'require form';
'require poll';
'require rpc';
'require ui';

/*
 * Stock ZTE FTTR slaves (G1615 family) registered over RoomPON
 * (zte-roompond). The fibre link of the same unit is in the FTTR overview;
 * both are joined here by serial number.
 */

var callStatus = rpc.declare({ object: 'zte.roompon', method: 'status', expect: { '': {} } });
var callList = rpc.declare({ object: 'zte.roompon', method: 'list', expect: { slaves: [] } });
var callInfo = rpc.declare({ object: 'zte.roompon', method: 'info', params: [ 'mac' ], expect: { '': {} } });
var callFttr = rpc.declare({ object: 'zte.fttr', method: 'status', expect: { '': {} } });

function mfCall(method) {
	return rpc.declare({ object: 'zte.roompon', method: method, params: [ 'mac' ], expect: { '': {} } });
}

var callSfuInfo = mfCall('sfu_info');
var callClients = mfCall('clients');
var callWifi = mfCall('wifi');
var callRadio = mfCall('radio');
var callReboot = mfCall('reboot');
var callResync = mfCall('resync');
var callForget = mfCall('forget');
var callUpgrade = rpc.declare({ object: 'zte.roompon', method: 'upgrade',
	params: [ 'mac', 'path', 'autoreboot' ], expect: { '': {} } });
var callWanled = rpc.declare({ object: 'zte.roompon', method: 'wanled',
	params: [ 'mac', 'state' ], expect: { '': {} } });

var FW_PATH = '/tmp/zte_roompon_fw.bin';

function fmtAge(s) {
	s = +s || 0;
	if (s < 60) return s + ' 秒';
	if (s < 3600) return Math.floor(s / 60) + ' 分';
	if (s < 86400) return Math.floor(s / 3600) + ' 小时 ' + Math.floor((s % 3600) / 60) + ' 分';
	return Math.floor(s / 86400) + ' 天 ' + Math.floor((s % 86400) / 3600) + ' 小时';
}

function badge(ok, yes, no) {
	return E('span', {
		'style': 'display:inline-block;padding:0 .5em;border-radius:3px;color:#fff;background:' +
			(ok ? '#2e7d32' : '#9e9e9e')
	}, ok ? yes : no);
}

function errText(err) {
	if (err && err.message)
		return err.message;
	return String(err);
}

function preJson(obj) {
	return E('pre', { 'style': 'max-height:28em;overflow:auto;white-space:pre-wrap;font-size:90%' },
		JSON.stringify(obj, null, 2));
}

return view.extend({
	load: function() {
		return Promise.all([
			L.resolveDefault(callStatus(), {}),
			L.resolveDefault(callList(), []),
			L.resolveDefault(callFttr(), {})
		]);
	},

	onuBySn: function(fttr, sn) {
		var onus = (fttr && fttr.onus) || [];
		if (!sn)
			return null;
		sn = String(sn).toUpperCase();
		for (var i = 0; i < onus.length; i++)
			if (String(onus[i].sn || '').toUpperCase() === sn)
				return onus[i];
		return null;
	},

	showResult: function(title, promise) {
		ui.showModal(title, [ E('p', { 'class': 'spinning' }, '正在向从光猫查询…') ]);
		return promise.then(function(res) {
			var body;
			if (res && res.ok === false)
				body = E('p', {}, '从光猫未应答：' + (res.error || '未知错误'));
			else
				body = preJson(res && res.response ? res.response : res);
			ui.showModal(title, [
				body,
				E('div', { 'class': 'right' }, [
					E('button', { 'class': 'btn', 'click': ui.hideModal }, '关闭')
				])
			]);
		}).catch(function(err) {
			ui.showModal(title, [
				E('p', {}, '调用失败：' + errText(err)),
				E('div', { 'class': 'right' }, [
					E('button', { 'class': 'btn', 'click': ui.hideModal }, '关闭')
				])
			]);
		});
	},

	openDetails: function(s) {
		var self = this;
		var mac = s.mac;
		ui.showModal('从光猫 ' + mac, [ E('p', { 'class': 'spinning' }, '正在读取…') ]);
		callInfo(mac).then(function(info) {
			var report = info.report || {};
			var rows = [
				[ '型号', report.DeviceType || '-' ],
				[ '厂商', report.Manufacturer || '-' ],
				[ '序列号', report.SN || '-' ],
				[ '硬件版本', report.HardwareVersion || '-' ],
				[ '软件版本', report.SoftwareVersion || '-' ],
				[ '上行类型', report.UpLinkType || '-' ],
				[ '端口', report.SupportedUniPorts || '-' ],
				[ 'LAN 地址', info.ip || '-' ]
			];
			var sfu = info.sfu_info || null;
			if (sfu) {
				rows.push([ 'CPU', (sfu.CpuPercent || '-') + ' %' ]);
				rows.push([ '内存', (sfu.MemPercent || '-') + ' %' ]);
			}
			var stations = info.stations || {};
			var staRows = Object.keys(stations).map(function(k) {
				var st = stations[k];
				return E('tr', { 'class': 'tr' }, [
					E('td', { 'class': 'td' }, k),
					E('td', { 'class': 'td' }, st.Interface || '-'),
					E('td', { 'class': 'td' }, st.PowerLevel ? st.PowerLevel + ' dBm' : '-'),
					E('td', { 'class': 'td' }, (st.downLinkNegotiationRate || '-') + ' / ' +
						(st.upLinkNegotiationRate || '-'))
				]);
			});
			var alarms = (info.alarms || []).slice(-5).reverse();

			var btn = function(label, fn) {
				return E('button', { 'class': 'btn cbi-button', 'click': fn }, label);
			};

			ui.showModal('从光猫 ' + mac, [
				E('table', { 'class': 'table' }, rows.map(function(r) {
					return E('tr', { 'class': 'tr' }, [
						E('td', { 'class': 'td left', 'style': 'width:30%' }, r[0]),
						E('td', { 'class': 'td left' }, r[1])
					]);
				})),
				E('h4', {}, '已上报的终端（' + staRows.length + '）'),
				staRows.length ? E('table', { 'class': 'table' }, [
					E('tr', { 'class': 'tr table-titles' }, [
						E('th', { 'class': 'th' }, 'MAC'),
						E('th', { 'class': 'th' }, '接口'),
						E('th', { 'class': 'th' }, '信号'),
						E('th', { 'class': 'th' }, '协商速率 下/上 (Mbps)')
					])
				].concat(staRows)) : E('p', {}, '无'),
				alarms.length ? E('h4', {}, '最近告警') : '',
				alarms.length ? preJson(alarms) : '',
				E('h4', {}, '实时查询（MF 指令）'),
				E('div', {}, s.mf ? [
					btn('设备信息', function() { self.showResult('设备信息', callSfuInfo(mac)); }), ' ',
					btn('终端列表', function() { self.showResult('终端列表', callClients(mac)); }), ' ',
					btn('Wi-Fi', function() { self.showResult('Wi-Fi', callWifi(mac)); }), ' ',
					btn('射频', function() { self.showResult('射频', callRadio(mac)); })
				] : E('p', {}, '该从光猫未声明支持 MF 指令。')),
				E('div', { 'class': 'right' }, [
					E('button', { 'class': 'btn', 'click': ui.hideModal }, '关闭')
				])
			]);
		}).catch(function(err) {
			ui.addNotification(null, E('p', {}, '读取失败：' + errText(err)), 'danger');
			ui.hideModal();
		});
	},

	doReboot: function(s) {
		if (!confirm('重启从光猫 ' + s.mac + '？'))
			return;
		this.showResult('重启', callReboot(s.mac));
	},

	doUpgrade: function(s) {
		var self = this;
		ui.uploadFile(FW_PATH).then(function() {
			if (!confirm('把上传的原厂固件推送给从光猫 ' + s.mac + ' 并在升级后自动重启？\n' +
				     '只接受与该型号匹配的 ZTE 原厂升级包。'))
				return;
			self.showResult('升级', callUpgrade(s.mac, FW_PATH, true));
		}).catch(function(err) {
			if (err && err.message !== 'Upload has been cancelled')
				ui.addNotification(null, E('p', {}, '上传失败：' + errText(err)), 'danger');
		});
	},

	doWanled: function(s, on) {
		callWanled(s.mac, on).then(function() {
			ui.addNotification(null, E('p', {}, '已发送 WAN 灯状态。'), 'info');
		}).catch(function(err) {
			ui.addNotification(null, E('p', {}, '发送失败：' + errText(err)), 'danger');
		});
	},

	doResync: function(s) {
		callResync(s.mac).then(function() {
			ui.addNotification(null, E('p', {}, '已重新下发注册信息（Mesh 开关、WAN 灯、主光猫 OUI/SN、链路信息）。'), 'info');
		});
	},

	doForget: function(s, container) {
		var self = this;
		if (!confirm('从列表中移除 ' + s.mac + '？从光猫下次上报时会重新出现。'))
			return;
		callForget(s.mac).then(function() { return self.refresh(container); });
	},

	renderStatus: function(st) {
		return E('div', { 'class': 'cbi-section' }, [
			E('h3', {}, '状态'),
			E('table', { 'class': 'table' }, [
				E('tr', { 'class': 'tr' }, [
					E('td', { 'class': 'td left', 'style': 'width:30%' }, 'RoomPON 服务'),
					E('td', { 'class': 'td left' }, st.listening ?
						[ badge(true, '运行中', ''), ' ', (st.device || '*') + ':' + (st.port || 23003) ] :
						badge(false, '', '未运行（需在 FTTR 主光猫上启用）'))
				]),
				E('tr', { 'class': 'tr' }, [
					E('td', { 'class': 'td left' }, '从光猫 / 会话'),
					E('td', { 'class': 'td left' }, (st.slaves || 0) + ' / ' + (st.sessions || 0))
				]),
				E('tr', { 'class': 'tr' }, [
					E('td', { 'class': 'td left' }, 'WAN 状态（同步到从光猫 WAN 灯）'),
					E('td', { 'class': 'td left' }, badge(!!st.wan_up, '已连接', '未连接'))
				]),
				E('tr', { 'class': 'tr' }, [
					E('td', { 'class': 'td left' }, 'Mesh 开关（下发给从光猫）'),
					E('td', { 'class': 'td left' }, badge(!!st.mesh_enable, '开', '关'))
				])
			])
		]);
	},

	renderTable: function(slaves, fttr, container) {
		var self = this;
		if (!slaves.length)
			return E('div', { 'class': 'cbi-section' }, [
				E('h3', {}, '原厂从光猫'),
				E('p', {}, '尚无原厂从光猫注册。原厂 ZTE 从光猫（如 G1615）在光纤注册并通过 DHCP 取得 LAN 地址后，' +
					'会自动连接网关的 23003 端口。')
			]);

		var rows = slaves.map(function(s) {
			var onu = self.onuBySn(fttr, s.SN);
			var acts = [
				E('button', { 'class': 'btn cbi-button', 'click': function() { self.openDetails(s); } }, '详情'), ' ',
				E('button', { 'class': 'btn cbi-button', 'click': function() { self.doReboot(s); },
					'disabled': (!s.registered || !s.mf) ? 'disabled' : null }, '重启'), ' ',
				E('button', { 'class': 'btn cbi-button', 'click': function() { self.doUpgrade(s); },
					'disabled': (!s.registered || !s.mf) ? 'disabled' : null }, '升级'), ' ',
				E('button', { 'class': 'btn cbi-button', 'click': function() { self.doResync(s); } }, '重新同步'), ' ',
				E('button', { 'class': 'btn cbi-button cbi-button-remove',
					'click': function() { self.doForget(s, container); } }, '移除')
			];
			return E('tr', { 'class': 'tr' }, [
				E('td', { 'class': 'td' }, [ E('strong', {}, s.DeviceType || '原厂从光猫'), E('br'), s.mac ]),
				E('td', { 'class': 'td' }, s.SN || '-'),
				E('td', { 'class': 'td' }, s.SoftwareVersion || '-'),
				E('td', { 'class': 'td' }, s.ip || '-'),
				E('td', { 'class': 'td' }, onu ?
					('ONU ' + onu.onu_id + ' · ' + (onu.state || '') +
					 (onu.distance_m ? ' · ' + Math.round(onu.distance_m) + ' m' : '')) : '-'),
				E('td', { 'class': 'td' }, [
					badge(s.online, '在线', '离线'), E('br'),
					s.registered ? fmtAge(s.since) : '未注册'
				]),
				E('td', { 'class': 'td' }, String(s.clients || 0)),
				E('td', { 'class': 'td' }, acts)
			]);
		});

		return E('div', { 'class': 'cbi-section' }, [
			E('h3', {}, '原厂从光猫'),
			E('table', { 'class': 'table' }, [
				E('tr', { 'class': 'tr table-titles' }, [
					E('th', { 'class': 'th' }, '设备'),
					E('th', { 'class': 'th' }, '序列号'),
					E('th', { 'class': 'th' }, '软件版本'),
					E('th', { 'class': 'th' }, 'LAN 地址'),
					E('th', { 'class': 'th' }, '光链路'),
					E('th', { 'class': 'th' }, '状态'),
					E('th', { 'class': 'th' }, '终端'),
					E('th', { 'class': 'th' }, '操作')
				])
			].concat(rows))
		]);
	},

	refresh: function(container) {
		var self = this;
		return this.load().then(function(res) {
			dom.content(container, [
				self.renderStatus(res[0] || {}),
				self.renderTable(res[1] || [], res[2] || {}, container)
			]);
		});
	},

	render: function(res) {
		var self = this;
		var live = E('div', {});
		dom.content(live, [
			this.renderStatus(res[0] || {}),
			this.renderTable(res[1] || [], res[2] || {}, live)
		]);

		var m = new form.Map('zte_roompon', '原厂从光猫（RoomPON）',
			'让原厂固件的 ZTE FTTR 从光猫（G1615 等）像接在原厂主光猫下一样注册和管理：' +
			'主光猫在 LAN 网桥的 TCP 23003 端口接收从光猫的上报，并向从光猫的 23002 端口下发指令。' +
			'Wi-Fi 名称和密码按原厂方式通过 EasyMesh（Mesh 组网）同步。');
		var s = m.section(form.NamedSection, 'global', 'roompon', '设置');
		var o;

		o = s.option(form.Flag, 'enabled', '启用');
		o.default = '1';
		o.rmempty = false;

		o = s.option(form.Flag, 'require_fttr', '仅在 FTTR 主光猫模式下运行');
		o.default = '1';
		o.rmempty = false;

		o = s.option(form.Value, 'poll_interval', '状态刷新间隔（秒）', '0 表示不定期查询从光猫的设备信息。');
		o.datatype = 'range(0,3600)';
		o.placeholder = '60';

		o = s.option(form.ListValue, 'mesh_enable', '下发的 Mesh 开关');
		o.value('auto', '跟随本机 Mesh 组网设置');
		o.value('1', '开');
		o.value('0', '关');
		o.default = 'auto';

		o = s.option(form.ListValue, 'debug', '日志');
		o.value('0', '关闭');
		o.value('1', '记录报文（密钥已隐藏）');
		o.value('2', '记录报文和十六进制内容');
		o.default = '0';

		poll.add(function() { return self.refresh(live); }, 10);

		return m.render().then(function(mapEl) {
			return E('div', {}, [ mapEl, live ]);
		});
	}
});
