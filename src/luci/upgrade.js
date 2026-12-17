'use strict';
'require view';
'require dom';
'require rpc';
'require ui';
'require poll';

var callStatus   = rpc.declare({ object: 'luci.xr_ab', method: 'status' });
var callVerify   = rpc.declare({ object: 'luci.xr_ab', method: 'verify' });
var callStage    = rpc.declare({ object: 'luci.xr_ab', method: 'stage', params: ['mode', 'keep_config'] });
var callSwitch   = rpc.declare({ object: 'luci.xr_ab', method: 'switch', params: ['mode'] });
var callConfirm  = rpc.declare({ object: 'luci.xr_ab', method: 'confirm' });
var callRollback = rpc.declare({ object: 'luci.xr_ab', method: 'rollback' });
var callClear    = rpc.declare({ object: 'luci.xr_ab', method: 'clear' });
var callReboot   = rpc.declare({ object: 'luci.xr_ab', method: 'reboot' });
var callCleanup  = rpc.declare({ object: 'luci.xr_ab', method: 'cleanup' });

var cssText = '\
.xrab-wrap{font-family:system-ui,-apple-system,"PingFang SC","Microsoft YaHei",sans-serif;font-size:13px;line-height:1.5}\
.xrab-grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(280px,1fr));gap:14px;margin:12px 0}\
.xrab-card{border:1px solid rgba(128,128,128,.28);border-radius:8px;padding:14px 16px;background:rgba(128,128,128,.04)}\
.xrab-card.active{border-left:4px solid #16a34a}\
.xrab-card.trial{border-left:4px solid #f59e0b}\
.xrab-card.standby{border-left:4px solid #64748b}\
.xrab-head{display:flex;align-items:center;justify-content:space-between;gap:8px;margin-bottom:10px}\
.xrab-title{font-size:15px;font-weight:600}\
.xrab-badges{display:flex;gap:6px;flex-wrap:wrap}\
.xrab-badge{display:inline-block;padding:2px 8px;border-radius:12px;font-size:11px;font-weight:600;color:#fff}\
.xrab-badge.green{background:#16a34a}\
.xrab-badge.blue{background:#2563eb}\
.xrab-badge.amber{background:#d97706}\
.xrab-badge.red{background:#dc2626}\
.xrab-badge.gray{background:#64748b}\
.xrab-kv{display:grid;grid-template-columns:110px 1fr;gap:4px 10px;font-size:12.5px}\
.xrab-k{opacity:.72}\
.xrab-v{font-family:ui-monospace,SFMono-Regular,Consolas,monospace;word-break:break-all}\
.xrab-health{display:flex;flex-wrap:wrap;gap:8px;margin-top:8px}\
.xrab-pill{padding:3px 10px;border-radius:14px;font-size:12px;font-weight:500;border:1px solid rgba(128,128,128,.25)}\
.xrab-pill.ok{background:rgba(22,163,74,.14);border-color:rgba(22,163,74,.45)}\
.xrab-pill.bad{background:rgba(220,38,38,.14);border-color:rgba(220,38,38,.45)}\
.xrab-banner{border-radius:8px;padding:12px 16px;margin:10px 0;border:1px solid #d97706;background:rgba(245,158,11,.12)}\
.xrab-bar{height:8px;border-radius:4px;background:rgba(128,128,128,.22);overflow:hidden;margin:8px 0}\
.xrab-bar>div{height:100%;background:#16a34a;transition:width .4s}\
.xrab-row{display:flex;flex-wrap:wrap;align-items:center;gap:12px;margin:10px 0}\
.xrab-actions{display:flex;flex-wrap:wrap;gap:10px;margin-top:12px}\
';

function fmtMiB(bytes) {
	if (!bytes || bytes <= 0) return '-';
	return (bytes / (1024 * 1024)).toFixed(2) + ' MiB';
}

function fmtTime(ts) {
	if (!ts || ts <= 0) return '-';
	try { return new Date(ts * 1000).toLocaleString(); } catch (e) { return String(ts); }
}

function injectStyle() {
	if (!document.getElementById('xrab-style')) {
		var s = document.createElement('style');
		s.id = 'xrab-style';
		s.textContent = cssText;
		document.head.appendChild(s);
	}
}

return view.extend({
	load: function() {
		return callStatus().catch(function(e) {
			return { ok: false, error: e ? e.message : 'RPC failed' };
		});
	},

	buildDashboard: function(st) {
		var self = this;
		if (!st || !st.ok) {
			return E('div', { 'class': 'alert-message error' },
				'无法读取 A/B 双槽状态：' + ((st && st.error) || '未知错误'));
		}

		var env = st.env || {};
		var running = st.running_slot;
		var other = running === 'a' ? 'b' : 'a';
		var inTrial = !!st.in_trial;
		var promotedThisBoot = !!st.promoted_this_boot;
		var failedTrial = !inTrial && env.pending && env.tries === '0';
		var armedTrial = !inTrial && env.pending && env.tries === '1';
		var nodes = [];

		/* Trial Banner */
		if (inTrial) {
			var ts = st.trial_state || {};
			var healthy = ts.healthy_s || 0;
			var target = ts.target_s || 60;
			var elapsed = ts.elapsed_s || 0;
			var budget = ts.budget_s || 180;
			var rem = Math.max(0, budget - elapsed);
			var pct = Math.min(100, Math.round((healthy * 100) / target));
			var polText = ts.policy === 'auto' ? '健康满 60 秒自动转正'
				: ts.policy === 'trial' ? '仅试用（需手动确认）' : '等待外部 Witness 签名或手动确认';
			nodes.push(E('div', { 'class': 'xrab-banner' }, [
				E('div', { 'style': 'font-weight:700;font-size:14px;margin-bottom:4px' },
					'当前处于槽位 ' + running.toUpperCase() + ' 试用状态（策略：' + polText + '）'),
				E('div', {}, '已运行 ' + elapsed + 's / ' + budget + 's（剩余回滚倒计时 ' + rem + 's） · 连续健康 ' + healthy + 's / ' + target + 's'),
				E('div', { 'class': 'xrab-bar' }, E('div', { 'style': 'width:' + pct + '%' })),
				E('div', { 'class': 'xrab-actions' }, [
					E('button', {
						'class': 'cbi-button cbi-button-apply',
						'click': ui.createHandlerFn(self, 'handleConfirm')
					}, '立即转正为永久槽'),
					E('button', {
						'class': 'cbi-button cbi-button-reset',
						'click': ui.createHandlerFn(self, 'handleRollback')
					}, '立即回滚至稳定槽 ' + (env.confirmed || '').toUpperCase())
				])
			]));
		} else if (promotedThisBoot) {
			nodes.push(E('div', { 'class': 'alert-message success' }, [
				E('span', {}, '槽位 ' + running.toUpperCase() + ' 已成功转正为永久启动槽！下次重启将自动以常规模式启动；如需立即再次刷写或切换槽位，请先重启一次。 '),
				E('button', {
					'class': 'cbi-button cbi-button-action',
					'style': 'margin-left:8px',
					'click': ui.createHandlerFn(self, 'handleReboot')
				}, '立即重启进入常规模式')
			]));
		} else if (failedTrial) {
			nodes.push(E('div', { 'class': 'alert-message warning' }, [
				E('span', {}, '检测到上次槽位 ' + env.pending.toUpperCase() + ' 试用未转正并已自动回滚到稳定槽 ' + (env.confirmed || '').toUpperCase() + '。下次升级会自动清理，也可手动清理。 '),
				E('button', {
					'class': 'cbi-button cbi-button-neutral',
					'style': 'margin-left:8px',
					'click': ui.createHandlerFn(self, 'handleClear')
				}, '清理试用记录')
			]));
		} else if (armedTrial) {
			nodes.push(E('div', { 'class': 'alert-message notice' }, [
				E('span', {}, '槽位 ' + env.pending.toUpperCase() + ' 已就绪并已设好单次试启动，重启后自动进入试用。 '),
				E('button', {
					'class': 'cbi-button cbi-button-action important',
					'style': 'margin-left:8px',
					'click': ui.createHandlerFn(self, 'handleReboot')
				}, '立即重启进入试用')
			]));
		}

		/* Slot Cards */
		var slotCards = ['a', 'b'].map(function(slot) {
			var info = (st.slots && st.slots[slot]) || {};
			var isRun = running === slot;
			var isConf = env.confirmed === slot;
			var isPend = env.pending === slot;
			var badges = [];
			if (isRun) badges.push(E('span', { 'class': 'xrab-badge green' }, '运行中'));
			if (isConf) badges.push(E('span', { 'class': 'xrab-badge blue' }, '永久稳定槽'));
			if (isPend && inTrial) badges.push(E('span', { 'class': 'xrab-badge amber' }, '试用中'));
			else if (isPend && env.tries === '1') badges.push(E('span', { 'class': 'xrab-badge amber' }, '待试启动'));
			else if (isPend && env.tries === '0') badges.push(E('span', { 'class': 'xrab-badge red' }, '上次试用已回滚'));
			if (!isRun && !isConf && !isPend) badges.push(E('span', { 'class': 'xrab-badge gray' }, '备用槽'));

			var cardCls = 'xrab-card ' + (isRun ? (inTrial ? 'trial' : 'active') : 'standby');
			var volFit = slot === 'a' ? 'fit_a (ubi0_6)' : 'fit_b (ubi0_8)';
			var volData = slot === 'a' ? 'data_a (ubi0_7)' : 'data_b (ubi0_9)';
			var verText = isRun ? (st.release || '-') : (info.description || '-');

			return E('div', { 'class': cardCls }, [
				E('div', { 'class': 'xrab-head' }, [
					E('div', { 'class': 'xrab-title' }, '槽位 ' + slot.toUpperCase()),
					E('div', { 'class': 'xrab-badges' }, badges)
				]),
				E('div', { 'class': 'xrab-kv' }, [
					E('div', { 'class': 'xrab-k' }, '系统卷 / 配置卷'),
					E('div', { 'class': 'xrab-v' }, volFit + ' · ' + volData),
					E('div', { 'class': 'xrab-k' }, isRun ? '当前版本' : 'FIT 标签'),
					E('div', { 'class': 'xrab-v' }, verText),
					E('div', { 'class': 'xrab-k' }, 'FIT / 根镜像大小'),
					E('div', { 'class': 'xrab-v' }, fmtMiB(info.bytes) + ' / ' + fmtMiB(info.rootfs_bytes)),
					E('div', { 'class': 'xrab-k' }, '构建时间'),
					E('div', { 'class': 'xrab-v' }, fmtTime(info.timestamp)),
					E('div', { 'class': 'xrab-k' }, '卷完整性'),
					E('div', { 'class': 'xrab-v' }, (!info.corrupted && !info.updating) ? 'OK' : '异常')
				])
			]);
		});
		nodes.push(E('div', { 'class': 'xrab-grid' }, slotCards));

		/* Health & Environment Summary */
		var h = st.health || {};
		var ov = st.overlay || {};
		function pill(label, ok) {
			return E('span', { 'class': 'xrab-pill ' + (ok ? 'ok' : 'bad') }, (ok ? '✓ ' : '✗ ') + label);
		}
		nodes.push(E('div', { 'class': 'xrab-card' }, [
			E('div', { 'class': 'xrab-head' }, [
				E('div', { 'class': 'xrab-title' }, '实时健康与双份引导环境'),
				E('span', { 'class': 'xrab-v' },
					'Env: ' + (env.valid ? 'CRC OK' : '异常') +
					' · 双份一致: ' + (env.agreed ? '是' : '否') +
					' · 序号 [' + ((env.serials && env.serials.join(', ')) || '-') + ']' +
					' · Overlay 剩余 ' + (ov.free_kb ? (ov.free_kb / 1024).toFixed(1) + ' MiB' : '-'))
			]),
			E('div', { 'class': 'xrab-health' }, [
				pill('挂载校验', !!st.mounts_ok),
				pill('硬件看门狗 (' + (h.wdt_left || 0) + 's)', !!h.wdt_ok),
				pill('NPU 8 核', !!h.npu),
				pill('三频 Wi-Fi 转发', !!h.bridge_radios),
				pill('有线上联 & IPv4', !!h.mgmt_wired),
				pill('SSH', !!h.ssh),
				pill('LuCI', !!h.luci),
				pill('存储空间', !!h.space)
			])
		]));

		/* Upgrade Card */
		var modeSelect = E('select', { 'id': 'xrab-mode', 'class': 'cbi-input-select' }, [
			E('option', { 'value': 'auto', 'selected': 'selected' }, '健康满 60 秒自动转正（推荐，异常自动回滚）'),
			E('option', { 'value': 'trial' }, '仅试用（需手动点击转正，180 秒超时自动回滚）'),
			E('option', { 'value': 'witness' }, '飞牛 Witness 外部签名确认（实验驱动验证）')
		]);
		var keepCheck = E('input', { 'id': 'xrab-keep', 'type': 'checkbox', 'checked': 'checked' });
		var canWrite = !inTrial && !promotedThisBoot && st.mounts_ok && env.valid && env.confirmed === running;

		nodes.push(E('div', { 'class': 'xrab-card', 'style': 'margin-top:14px' }, [
			E('div', { 'class': 'xrab-title', 'style': 'margin-bottom:6px' },
				'上传并刷入非活动槽（目标：槽位 ' + other.toUpperCase() + '）'),
			E('div', { 'style': 'opacity:.78;margin-bottom:10px' },
				'仅接受本机 Ed25519 签名的双槽升级包（.tar）。校验通过后只写入备用槽 ' + other.toUpperCase() +
				'，当前稳定槽 ' + running.toUpperCase() + ' 保持完全不动；试用异常或看门狗复位将自动回滚。'),
			E('div', { 'class': 'xrab-row' }, [
				E('label', { 'style': 'display:flex;align-items:center;gap:6px;cursor:pointer' }, [
					keepCheck, E('span', {}, '保留当前网络、无线及密钥配置并自动迁移到目标槽')
				])
			]),
			E('div', { 'class': 'xrab-row' }, [
				E('label', {}, '试启动转正策略：'),
				modeSelect
			]),
			E('div', { 'class': 'xrab-actions' }, [
				E('button', {
					'class': 'cbi-button cbi-button-action important',
					'disabled': canWrite ? null : 'disabled',
					'click': ui.createHandlerFn(self, 'handleUpload')
				}, '选择并校验双槽升级包 (.tar)...'),
				E('button', {
					'class': 'cbi-button cbi-button-neutral',
					'disabled': canWrite ? null : 'disabled',
					'click': ui.createHandlerFn(self, 'handleSwitch')
				}, '安全切换至现有备用槽 ' + other.toUpperCase() + '（试启动）')
			])
		]));

		return E('div', {}, nodes);
	},

	render: function(st) {
		var self = this;
		injectStyle();
		this._status = st;
		this._container = E('div', {}, this.buildDashboard(st));
		if (st && st.in_trial) {
			poll.add(function() {
				return callStatus().then(function(next) {
					self._status = next;
					dom.content(self._container, self.buildDashboard(next));
				}).catch(function() {});
			}, 2);
		}
		return E('div', { 'class': 'cbi-map xrab-wrap' }, [
			E('h2', {}, 'XR1710G · A/B 双槽无损升级'),
			this._container
		]);
	},

	handleUpload: function(ev) {
		var self = this;
		var btn = ev.target;
		var modeEl = document.getElementById('xrab-mode');
		var keepEl = document.getElementById('xrab-keep');
		var mode = modeEl ? modeEl.value : 'auto';
		var keep = (!keepEl || keepEl.checked) ? 1 : 0;

		return ui.uploadFile('/tmp/xr-ab-upload.tar', btn).then(function() {
			ui.showModal('正在校验升级包…', [
				E('p', { 'class': 'spinning' }, '正在执行 Ed25519 签名、FIT 布局、4 KiB 页对齐与设备树槽位绑定校验…')
			]);
			return callVerify();
		}).then(function(res) {
			ui.hideModal();
			if (!res || !res.ok) {
				callCleanup();
				ui.addNotification(null, E('p', '升级包校验未通过：' + ((res && res.error) || '未知错误')), 'error');
				return;
			}
			var man = res.manifest || {};
			var rows = [
				E('div', { 'class': 'xrab-k' }, '签名与结构'), E('div', { 'class': 'xrab-v' }, 'Ed25519 & FIT/DTB 校验通过'),
				E('div', { 'class': 'xrab-k' }, '写入目标槽'), E('div', { 'class': 'xrab-v' }, '槽位 ' + res.target_slot.toUpperCase() + '（不改动当前稳定槽 ' + res.running_slot.toUpperCase() + '）'),
				E('div', { 'class': 'xrab-k' }, '镜像大小'), E('div', { 'class': 'xrab-v' }, fmtMiB(res.bytes) + ' (' + res.bytes + ' B)'),
				E('div', { 'class': 'xrab-k' }, 'SHA-256'), E('div', { 'class': 'xrab-v' }, res.sha256),
				E('div', { 'class': 'xrab-k' }, '配置迁移'), E('div', { 'class': 'xrab-v' }, keep ? '保留并迁移当前 21 项核心配置' : '使用目标槽干净默认配置'),
				E('div', { 'class': 'xrab-k' }, '转正策略'), E('div', { 'class': 'xrab-v' }, mode)
			];
			if (man.version) {
				rows.unshift(E('div', { 'class': 'xrab-k' }, '目标版本'), E('div', { 'class': 'xrab-v' }, man.version + (man.revision ? ' (' + man.revision + ')' : '')));
			}
			ui.showModal('确认写入备用槽并重启试用', [
				E('div', { 'class': 'xrab-kv', 'style': 'margin-bottom:14px' }, rows),
				E('div', { 'class': 'right' }, [
					E('button', {
						'class': 'cbi-button cbi-button-neutral',
						'click': function() { callCleanup(); ui.hideModal(); }
					}, '取消'),
					' ',
					E('button', {
						'class': 'cbi-button cbi-button-action important',
						'click': ui.createHandlerFn(self, 'executeStage', mode, keep)
					}, '开始写入并重启试用')
				])
			]);
		}).catch(function(e) {
			ui.hideModal();
			callCleanup();
			ui.addNotification(null, E('p', '上传或校验失败：' + (e ? e.message : e)), 'error');
		});
	},

	executeStage: function(mode, keep) {
		ui.showModal('正在写入非活动槽…', [
			E('p', { 'class': 'spinning' }, '正在迁移配置、写入 UBI 备用槽、全量回读核验 SHA-256 并设置单次试启动，请勿断电…')
		]);
		return callStage(mode, keep).then(function(res) {
			if (!res || !res.ok) {
				ui.hideModal();
				ui.addNotification(null, E('p', '写入失败（稳定槽未改动）：' + ((res && res.error) || '未知错误')), 'error');
				return;
			}
			ui.showModal('写入并校验成功，正在重启进入试用…', [
				E('p', { 'class': 'spinning' }, '备用槽 ' + res.target_slot.toUpperCase() + ' 已通过回读验证。设备正在重启，上线后将自动检测系统、看门狗、NPU 与三频健康状态…')
			]);
			return callReboot().then(function() {
				ui.awaitReconnect(window.location.host);
			});
		}).catch(function(e) {
			ui.hideModal();
			ui.addNotification(null, E('p', '执行失败：' + (e ? e.message : e)), 'error');
		});
	},

	handleSwitch: function() {
		var self = this;
		var modeEl = document.getElementById('xrab-mode');
		var mode = modeEl ? modeEl.value : 'auto';
		var other = (this._status && this._status.running_slot === 'a') ? 'B' : 'A';
		ui.showModal('确认切换至备用槽 ' + other, [
			E('p', {}, '将以受保护的单次试启动方式切换至备用槽 ' + other + '（保留其原有配置，不覆写当前槽；若启动异常将自动回滚）。'),
			E('div', { 'class': 'right' }, [
				E('button', { 'class': 'cbi-button cbi-button-neutral', 'click': ui.hideModal }, '取消'),
				' ',
				E('button', {
					'class': 'cbi-button cbi-button-action important',
					'click': function() {
						ui.showModal('正在校验备用槽并设置试启动…', [E('p', { 'class': 'spinning' }, '请勿断电…')]);
						callSwitch(mode).then(function(res) {
							if (!res || !res.ok) {
								ui.hideModal();
								ui.addNotification(null, E('p', '切换失败：' + ((res && res.error) || '未知错误')), 'error');
								return;
							}
							ui.showModal('正在重启进入槽位 ' + other + '…', [E('p', { 'class': 'spinning' }, '等待设备重新上线…')]);
							return callReboot().then(function() { ui.awaitReconnect(window.location.host); });
						}).catch(function(e) {
							ui.hideModal();
							ui.addNotification(null, E('p', e.message), 'error');
						});
					}
				}, '确认切换并重启')
			])
		]);
	},

	handleConfirm: function() {
		var self = this;
		ui.showModal('正在确认转正…', [E('p', { 'class': 'spinning' }, '正在复核本机健康并双份持久化确认槽位…')]);
		return callConfirm().then(function(res) {
			ui.hideModal();
			if (!res || !res.ok) {
				ui.addNotification(null, E('p', '转正失败：' + ((res && res.error) || '未知错误')), 'error');
			} else if (res.confirmed) {
				ui.addNotification(null, E('p', '槽位 ' + res.slot.toUpperCase() + ' 已永久转正！'), 'info');
			} else {
				ui.addNotification(null, E('p', '已提交转正请求，将在开机满 60 秒且全部健康检查通过时立即转正。'), 'info');
			}
			return callStatus().then(function(next) {
				self._status = next;
				dom.content(self._container, self.buildDashboard(next));
			});
		});
	},

	handleRollback: function() {
		ui.showModal('确认立即回滚？', [
			E('p', {}, '设备将立即重启并回退到原永久稳定槽。'),
			E('div', { 'class': 'right' }, [
				E('button', { 'class': 'cbi-button cbi-button-neutral', 'click': ui.hideModal }, '取消'),
				' ',
				E('button', {
					'class': 'cbi-button cbi-button-reset',
					'click': function() {
						ui.showModal('正在回滚重启…', [E('p', { 'class': 'spinning' }, '等待稳定槽重新上线…')]);
						callRollback().then(function() {
							ui.awaitReconnect(window.location.host);
						}).catch(function(e) {
							ui.hideModal();
							ui.addNotification(null, E('p', e.message), 'error');
						});
					}
				}, '立即回滚')
			])
		]);
	},

	handleClear: function() {
		var self = this;
		return callClear().then(function(res) {
			if (!res || !res.ok) {
				ui.addNotification(null, E('p', '清理失败：' + ((res && res.error) || '未知错误')), 'error');
				return;
			}
			ui.addNotification(null, E('p', '已清理失败试用记录，双份启动环境已恢复干净稳定态。'), 'info');
			return callStatus().then(function(next) {
				self._status = next;
				dom.content(self._container, self.buildDashboard(next));
			});
		});
	},

	handleReboot: function() {
		ui.showModal('正在重启…', [E('p', { 'class': 'spinning' }, '等待设备重新上线…')]);
		return callReboot().then(function() { ui.awaitReconnect(window.location.host); });
	},

	handleSaveApply: null,
	handleSave: null,
	handleReset: null
});
