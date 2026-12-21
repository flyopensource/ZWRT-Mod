'use strict';
'require view';
'require dom';
'require poll';
'require zte-fttr.api as api';

return view.extend({
	busy: false,
	refreshSeq: 0,

	load: function() {
		api.ensureCss();
		return api.getDashboard();
	},

	renderContent: function(data, container) {
		var self = this;
		if (!data || !data.supported) {
			return E('div', { 'class': 'zfttr-card' }, [
				E('h3', { 'class': 'zfttr-title' }, '当前机型未检测到 FTTR 下行伴随光模块'),
				E('p', { 'class': 'zfttr-sub' }, '本功能需要搭载 ZX279201 伴随 mini-OLT 与下行 BOSA 的 FTTR 主网关硬件（如 ZTE G7615AV5、G100P-17N3 等）。')
			]);
		}
		var cfg = data.config || {};
		var fttrEnabled = cfg.enabled === true;
		var olt = data.olt || {};
		var onus = data.onus || [];

		var fmtNum = function(v, digits, unit) {
			if (v === null || v === undefined || v === '')
				return '--';
			var n = Number(v);
			return isFinite(n) ? (n.toFixed(digits) + unit) : '--';
		};

		var budgetRows = onus.map(function(o) {
			var loss = (api.validDbm(olt.tx_dbm) && api.validDbm(o.onu_rx_dbm)) ?
				((Number(olt.tx_dbm) - Number(o.onu_rx_dbm)).toFixed(2) + ' dB') : '--';
			var rxSt = o.online ? api.rxPowerStatus(o.onu_rx_dbm) : null;
			return E('tr', {}, [
				E('td', {}, [ String(o.display_name || o.alias || o.sn || '-') ]),
				E('td', {}, o.online ? (Number(o.distance_m || 0).toFixed(1) + ' m') : '-'),
				E('td', {}, api.fmtDbm(olt.tx_dbm)),
				E('td', {}, [
					E('span', {}, api.fmtDbm(o.onu_rx_dbm)),
					(rxSt && rxSt.tone !== 'ok' && rxSt.tone !== 'muted') ? E('span', { 'style': 'margin-left:5px;' }, api.pill(rxSt.tone, rxSt.text)) : '',
					api.opticalFixMark(o)
				]),
				E('td', {}, loss),
				E('td', {}, [ E('span', {}, api.fmtDbm(o.onu_tx_dbm)), api.opticalFixMark(o) ]),
				E('td', {}, o.onu_id >= 0 ? E('button', {
					'type': 'button',
					'class': 'zfttr-btn ' + (o.blocked ? '' : 'zfttr-btn-danger'),
					'click': function() {
						var doToggle = function() {
							self.busy = true;
							return api.oltAction({
								cmd: o.blocked ? 'unisolate_onu' : 'isolate_onu',
								onu_id: o.onu_id
							}).then(function(res) {
								if (res && res.ok === false) {
									self.busy = false;
									return res;
								}
								return api.getDashboard().then(function(d) {
									self.busy = false;
									dom.content(container, self.renderContent(d, container));
									return res;
								});
							}).catch(function(err) {
								self.busy = false;
								throw err;
							});
						};
						if (!o.blocked) {
							api.confirmModal('手工隔离从光猫', '确认手工隔离从光猫 [' + (o.display_name || o.alias || o.sn) + ']？该节点发光器将被 PLOAM 关断。', '确认隔离', doToggle);
							return;
						}
						doToggle();
					}
				}, o.blocked ? '解除隔离' : '手工隔离') : '-')
			]);
		});

		var bobChip = olt.bob_chip || 'UX3326';
		var calFile = olt.cal_file || 'bob_ux3326.bin';
		var calPill = !fttrEnabled ? api.pill('muted', 'FTTR 下行服务未启用') :
			(olt.calibrated ? api.pill('ok', calFile + ' 校准已加载 (' + olt.cal_crc32 + ')') :
			(olt.hw_ready && olt.bob_id_ok === false) ? api.pill('warn', '未识别到 ' + bobChip + ' 芯片，下行激光保持关闭') :
			(olt.cal_loaded === false) ? api.pill('warn', '未找到可用的 ' + calFile + '，下行激光保持关闭') :
			api.pill('warn', '未加载 ' + bobChip + ' 校准表'));
		var hwUpTxt = olt.hw_upstream === 'on' ? '已启用 (NPU)' : (olt.hw_upstream === 'held' ? '已暂停 (重启保护)' : (fttrEnabled ? '已关闭 (软转)' : '--'));

		return E('div', { 'class': 'zfttr-root' }, [
			!fttrEnabled ? E('div', { 'class': 'zfttr-card', 'style': 'border-left:4px solid #64748b;' }, [
				E('div', { 'class': 'zfttr-sub' }, 'FTTR 下行光口当前已关闭，光模块处于待机状态。如需查看下行 DDM 遥测，请前往「从光猫准入与业务」开启“启用 FTTR 下行光口”。')
			]) : '',
			E('div', { 'class': 'zfttr-card' }, [
				E('div', { 'class': 'zfttr-head' }, [
					E('h3', { 'class': 'zfttr-title' }, '下行 OLT 光模块 DDM 与链路诊断'),
					calPill
				]),
				E('div', { 'class': 'zfttr-stats' }, [
					E('div', { 'class': 'zfttr-stat' }, [ E('div', { 'class': 'zfttr-stat-k' }, '1490nm 连续发光功率'), E('div', { 'class': 'zfttr-stat-v' }, api.fmtDbm(olt.tx_dbm)) ]),
					E('div', { 'class': 'zfttr-stat' }, [ E('div', { 'class': 'zfttr-stat-k' }, '激光器偏置电流'), E('div', { 'class': 'zfttr-stat-v' }, fmtNum(olt.bias_ma, 2, ' mA')) ]),
					E('div', { 'class': 'zfttr-stat' }, [ E('div', { 'class': 'zfttr-stat-k' }, 'BOSA 模块温度'), E('div', { 'class': 'zfttr-stat-v' }, fmtNum(olt.temp_c, 1, ' °C')) ]),
					E('div', { 'class': 'zfttr-stat' }, [ E('div', { 'class': 'zfttr-stat-k' }, '供电电压 Vcc'), E('div', { 'class': 'zfttr-stat-v' }, fmtNum(olt.vcc_v, 3, ' V')) ]),
					E('div', { 'class': 'zfttr-stat' }, [ E('div', { 'class': 'zfttr-stat-k' }, '光口硬件转发'), E('div', { 'class': 'zfttr-stat-v' }, hwUpTxt) ]),
					E('div', { 'class': 'zfttr-stat' }, [ E('div', { 'class': 'zfttr-stat-k' }, '重启保护触发'), E('div', { 'class': 'zfttr-stat-v' }, fttrEnabled ? api.hwGuardTrips(olt) : '--') ]),
					E('div', { 'class': 'zfttr-stat' }, [ E('div', { 'class': 'zfttr-stat-k' }, '上行 BIP 误码 / 相位重锁'), E('div', { 'class': 'zfttr-stat-v' }, fttrEnabled ? ((olt.bip_errors || 0) + ' / ' + (olt.relocks || 0) + ' 次') : '--') ]),
					E('div', { 'class': 'zfttr-stat' }, [ E('div', { 'class': 'zfttr-stat-k' }, '流氓常发光检测'), E('div', { 'class': 'zfttr-stat-v' }, !fttrEnabled ? '--' : (olt.rogue_alarm ? ('告警 (ONU #' + olt.rogue_slot + ')') : '正常')) ])
				])
			]),
			E('div', { 'class': 'zfttr-card' }, [
				E('div', { 'class': 'zfttr-head' }, [ E('h3', { 'class': 'zfttr-title' }, '分光支路双向光链路衰减预算与隔离诊断') ]),
				E('div', { 'class': 'zfttr-table-wrap' }, [
					E('table', { 'class': 'zfttr-table' }, [
						E('thead', {}, E('tr', {}, [
							E('th', {}, '从光猫节点'), E('th', {}, 'EqD 测距'), E('th', {}, '主光猫发光'),
							E('th', {}, '从光猫收光 (RX)'), E('th', {}, '下行全程光衰'), E('th', {}, '从光猫发光 (TX)'),
							E('th', {}, '故障隔离')
						])),
						E('tbody', {}, budgetRows.length ? budgetRows : [
							E('tr', {}, E('td', { 'colspan': 7, 'style': 'text-align:center;color:var(--zfttr-muted);padding:16px;' }, '暂无从光猫光链路遥测数据'))
						])
					])
				])
			])
		]);
	},

	render: function(data) {
		var container = E('div');
		var self = this;
		dom.content(container, this.renderContent(data, container));
		poll.add(function() {
			if (self.busy)
				return Promise.resolve();
			var seq = ++self.refreshSeq;
			return api.getDashboard().then(function(d) {
				if (seq === self.refreshSeq && !self.busy)
					dom.content(container, self.renderContent(d, container));
			});
		}, 5);
		return container;
	},

	handleSaveApply: null,
	handleSave: null,
	handleReset: null
});
