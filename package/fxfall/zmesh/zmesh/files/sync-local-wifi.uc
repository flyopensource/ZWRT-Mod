#!/usr/bin/env ucode
'use strict';
/*
 * SPDX-License-Identifier: GPL-2.0-only
 * Sync /etc/config/zmesh controller wireless settings to local /etc/config/wireless.
 * Idempotent: only commits and reloads Wi-Fi when at least one UCI option changes.
 *
 * Stock-style takeover: the user's own AP keeps its section and only gets the
 * profile values. Before the first change of an option on a user wifi-iface or
 * wifi-device its value is saved as zmesh_orig_<opt> ('__unset__' when it was
 * absent), so turning Mesh off puts back exactly what the user had.
 *
 *   (no flag)         take over (controller), or restore when Mesh is off
 *   --force           also sync an untouched default profile
 *   --restore         put the saved user values back, drop zmesh_* sections
 *   --legacy-cleanup  only drop sections left by the old zte-meshd (agent:
 *                     its mesh Wi-Fi moves onto the suspended user APs)
 *   --no-reload       commit without reloading Wi-Fi (uci-defaults)
 */
import { cursor } from 'uci';
import { open, readfile } from 'fs';

const force = ('--force' in ARGV);
const want_restore = ('--restore' in ARGV);
const legacy_only = ('--legacy-cleanup' in ARGV);
const no_reload = ('--no-reload' in ARGV);
const ZMESH_UNSET = '__unset__';
const uci = cursor();
uci.load('zmesh');
let g = uci.get_all('zmesh', 'global') || {};

function reload_wifi() {
	if (!no_reload)
		system('ubus call network reload >/dev/null 2>&1 || (/sbin/wifi reload >/dev/null 2>&1 &)');
}

/* Sections this script (or the old zte-meshd) created: removed on restore */
function own_section(s) {
	const sn = s['.name'] || '';
	return s.zmesh_managed == '1' || index(sn, 'zmesh_guest_') == 0 ||
	       index(sn, 'zmesh_iot_') == 0;
}

/*
 * Put the user's Wi-Fi back. with_markers=false only removes what the old
 * zte-meshd left behind (managed VAPs/MLD, suspended user APs) and keeps the
 * saved values, for nodes whose Wi-Fi now belongs to zmesh-agent.
 */
function restore_wireless(with_markers) {
	if (!uci.load('wireless'))
		return false;
	const secs = [];
	for (let t in [ 'wifi-iface', 'wifi-device', 'wifi-mld' ])
		uci.foreach('wireless', t, (s) => { push(secs, s); });
	let dirty = false;
	for (let s in secs) {
		const sn = s['.name'];
		if (own_section(s)) {
			if (with_markers || s.zmesh_managed == '1') {
				uci.delete('wireless', sn);
				dirty = true;
			}
			continue;
		}
		if (s.zmesh_suspended == '1') {
			uci.set('wireless', sn, 'disabled', '0');
			uci.delete('wireless', sn, 'zmesh_suspended');
			dirty = true;
		}
		if (!with_markers)
			continue;
		for (let k, v in s) {
			if (index(k, 'zmesh_orig_') != 0)
				continue;
			const opt = substr(k, 11);
			if (v == ZMESH_UNSET)
				uci.delete('wireless', sn, opt);
			else
				uci.set('wireless', sn, opt, v);
			uci.delete('wireless', sn, k);
			dirty = true;
		}
		if (s.zmesh_fh != null) {
			uci.delete('wireless', sn, 'zmesh_fh');
			dirty = true;
		}
	}
	if (dirty) {
		uci.commit('wireless');
		reload_wifi();
	}
	return dirty;
}

/*
 * --legacy-cleanup on an agent / FTTR slave. zte-meshd broadcast the mesh
 * Wi-Fi from its own zmesh_ap_<radio> sections and kept the user's AP
 * suspended. Dropping the managed AP and waking the user AP as it is would
 * bring up the unit's pre-mesh Wi-Fi (often the open firmware default) until
 * the controller's config arrives over WSC, or for good when it never
 * arrives. Instead move the mesh SSID/security of each radio onto its
 * suspended user AP (user values saved as zmesh_orig_* for a later restore;
 * an open one is restored switched off). A suspended AP with no managed AP
 * on its radio stays off while it is open; zmesh-agent enables it when it
 * applies the controller's config.
 */
const CARRY_OPTS = [ 'ssid', 'encryption', 'key', 'hidden', 'ieee80211r',
		     'mobility_domain', 'ft_over_ds', 'ieee80211k', 'bss_transition' ];

function carry_legacy_wifi() {
	if (!uci.load('wireless'))
		return;
	const ifaces = [];
	uci.foreach('wireless', 'wifi-iface', (s) => { push(ifaces, s); });
	const lan_ap = (s) => (s.mode || 'ap') == 'ap' && !s.mld &&
		(!s.network || s.network == 'lan');
	const mesh_ap = {};
	for (let s in ifaces) {
		const sn = s['.name'] || '';
		if (s.zmesh_managed == '1' && lan_ap(s) && s.device && !mesh_ap[s.device] &&
		    index(sn, 'zmesh_guest_') != 0 && index(sn, 'zmesh_iot_') != 0)
			mesh_ap[s.device] = s;
	}
	let dirty = false;
	for (let s in ifaces) {
		const sn = s['.name'];
		if (s.zmesh_suspended != '1' || own_section(s) || !lan_ap(s))
			continue;
		const m = mesh_ap[s.device];
		if (!m) {
			if ((s.encryption || 'none') == 'none') {
				/* Stays off, also after a later --restore */
				uci.delete('wireless', sn, 'zmesh_suspended');
				uci.set('wireless', sn, 'disabled', '1');
				dirty = true;
			}
			continue;
		}
		for (let o in CARRY_OPTS) {
			const v = m[o];
			const cur = s[o];
			if ((v == null && cur == null) || (v != null && cur != null && '' + v === '' + cur))
				continue;
			if (s[`zmesh_orig_${o}`] == null)
				uci.set('wireless', sn, `zmesh_orig_${o}`, (cur == null) ? ZMESH_UNSET : cur);
			if (v == null)
				uci.delete('wireless', sn, o);
			else
				uci.set('wireless', sn, o, v);
		}
		if (m.ieee80211r == '1')
			uci.set('wireless', sn, 'ft_psk_generate_local', '1');
		/* An open pre-mesh AP is not woken again by a later --restore */
		if ((s.encryption || 'none') == 'none' && s.zmesh_orig_disabled == null)
			uci.set('wireless', sn, 'zmesh_orig_disabled', '1');
		/* Taken over by the mesh now: restore_wireless(false) leaves it alone */
		uci.delete('wireless', sn, 'zmesh_suspended');
		uci.set('wireless', sn, 'disabled', '0');
		mesh_ap[s.device] = null;
		dirty = true;
	}
	if (dirty)
		uci.commit('wireless');
}

/* Wi-Fi of an agent / FTTR slave belongs to zmesh-agent: never touch it here */
const agent_owned = (g.role == 'agent' || g.role == 'slave' || g.fttr_slave == '1');

if (legacy_only) {
	if (agent_owned)
		carry_legacy_wifi();
	restore_wireless(false);
	exit(0);
}
if (want_restore) {
	if (!agent_owned)
		restore_wireless(true);
	exit(0);
}
if (agent_owned)
	exit(0);
/* Mesh off, or wired controller that must leave the local Wi-Fi alone */
if (g.enabled != '1' || g.role == 'master') {
	restore_wireless(true);
	exit(0);
}

function rand_hex(n) {
	const fp = open('/dev/urandom', 'r');
	const raw = fp ? fp.read(n) : null;
	if (fp)
		fp.close();
	let hex = '';
	for (let i = 0; i < n; i++)
		hex += sprintf('%02x', raw ? ord(raw, i) : (time() + i * 131) & 0xff);
	return hex;
}

/* A user AP that can carry the Mesh fronthaul on radio @dev */
function user_ap_ok(s, dev) {
	const sn = s['.name'] || '';
	if (s.device != dev || own_section(s) || index(sn, 'zmesh_') == 0 || s.mld)
		return false;
	if ((s.mode || 'ap') != 'ap' || s.disabled == '1' || s.isolate == '1')
		return false;
	if (s.network && s.network != 'lan')
		return false;
	return length('' + (s.ssid || '')) > 0;
}

/*
 * uci-only controller bootstrap. A controller switched on through uci alone
 * (91-zmesh-edition, 90-zmesh-migrate) still has the untouched profile
 * (default SSID, no key). Those scripts set import_local_wifi=1; then import
 * the user's own APs into the profile as they are (2.4G -> ssid/passphrase,
 * 5G -> *_5g, second 5G/6G -> *_5gh) so that enabling Mesh changes no SSID
 * and the agents get the same Wi-Fi as this unit. Not done on the bare
 * package default (enabled controller): the profile stays untouched there,
 * so zmesh-agent keeps adopting the unit. Returns false while no usable AP
 * exists (retried on the next start).
 */
function bootstrap_profile(radios) {
	const imp = {};
	for (let r in radios) {
		if (imp[r.band])
			continue;
		uci.foreach('wireless', 'wifi-iface', (s) => {
			if (!imp[r.band] && user_ap_ok(s, r.name))
				imp[r.band] = s;
		});
	}
	const prim = imp['2g'] || imp['5g'] || imp['5gh'] || imp['6g'];
	if (!prim)
		return false;
	const enc_of = (s) => '' + (s.encryption || (length('' + (s.key || '')) ? 'psk2' : 'none'));
	const set = (o, v) => uci.set('zmesh', 'global', o, '' + v);
	set('ssid', prim.ssid);
	set('passphrase', prim.key || '');
	uci.delete('zmesh', 'global', 'key');
	set('encryption', enc_of(prim));
	set('hidden', (prim.hidden == '1') ? '1' : '0');
	const b5 = imp['5g'];
	if (b5) {
		set('ssid_5g', b5.ssid);
		set('key_5g', b5.key || '');
		set('encryption_5g', enc_of(b5));
		if (b5 != prim && (b5.ssid != prim.ssid || (b5.key || '') != (prim.key || '')))
			set('smart_connect', '0');
	}
	const b5h = imp['5gh'] || imp['6g'];
	if (b5h && b5h != b5) {
		set('ssid_5gh', b5h.ssid);
		set('key_5gh', b5h.key || '');
		set('encryption_5gh', enc_of(b5h));
	}
	if (length('' + (g.mesh_token || '')) < 16)
		set('mesh_token', rand_hex(16));
	if (length('' + (g.mesh_key || '')) < 8)
		set('mesh_key', substr(rand_hex(12), 0, 24));
	uci.delete('zmesh', 'global', 'import_local_wifi');
	uci.commit('zmesh');
	uci.load('zmesh');
	g = uci.get_all('zmesh', 'global') || {};
	return true;
}

function profile_untouched() {
	const s = trim('' + (g.ssid || ''));
	const k = trim('' + (g.passphrase || g.key || ''));
	return (s == '' || s == 'ZMesh') && length(k) == 0 && g.onboard_state != 'configured';
}

uci.load('wireless');
const radios = [];
let seen_5g = false;
uci.foreach('wireless', 'wifi-device', (s) => {
	const name = s['.name'];
	if (!name)
		return;
	let band = lc('' + (s.band || ''));
	if (band != '2g' && band != '5g' && band != '6g') {
		const hw = lc('' + (s.hwmode || ''));
		const ch = +(s.channel || 0);
		if (hw == '11a' || ch >= 36)
			band = '5g';
		else
			band = '2g';
	}
	if (band == '5g') {
		if (seen_5g)
			band = '5gh';
		else
			seen_5g = true;
	}
	push(radios, { name, band, sec: s });
});

if (length(radios) == 0)
	exit(0);

if (!force && g.role == 'controller' && g.import_local_wifi == '1' && profile_untouched())
	bootstrap_profile(radios);

const ssid = trim('' + (g.ssid || ''));
if (length(ssid) == 0)
	exit(0);

const key = trim('' + (g.passphrase || g.key || ''));
const enc_raw = trim('' + (g.encryption || 'sae-mixed'));

/* Protect factory-default Wi-Fi until user configures ZMesh or forces sync */
if (!force && ssid == 'ZMesh' && length(key) == 0 && g.onboard_state != 'configured')
	exit(0);

/* Locate optional local node override matching bridge MAC */
const bridge = trim('' + (g.bridge || 'br-lan'));
const local_mac = lc(trim('' + (readfile(`/sys/class/net/${bridge}/address`) || '')));
let local_ov = null;
if (length(local_mac) >= 12) {
	uci.foreach('zmesh', 'node', (s) => {
		if (lc(trim('' + (s.node_id || s.al_mac || ''))) == local_mac)
			local_ov = s;
	});
}

let changed = false;

/* Record the user's value once, before the first change (own sections excluded) */
function save_orig(sec, opt) {
	if (index(sec, 'zmesh_') == 0)
		return;
	const k = `zmesh_orig_${opt}`;
	if (uci.get('wireless', sec, k) != null)
		return;
	const cur = uci.get('wireless', sec, opt);
	uci.set('wireless', sec, k, (cur == null) ? ZMESH_UNSET : cur);
}

function set_if_diff(sec, opt, val) {
	const cur = uci.get('wireless', sec, opt);
	if (('' + (cur ?? '')) !== ('' + val)) {
		save_orig(sec, opt);
		uci.set('wireless', sec, opt, '' + val);
		changed = true;
	}
}

function del_if_set(sec, opt) {
	const cur = uci.get('wireless', sec, opt);
	if (cur != null) {
		save_orig(sec, opt);
		uci.delete('wireless', sec, opt);
		changed = true;
	}
}

function list_eq(a, b) {
	const aa = (type(a) == 'array') ? a : (a ? [ a ] : []);
	const bb = (type(b) == 'array') ? b : (b ? [ b ] : []);
	if (length(aa) != length(bb))
		return false;
	for (let i = 0; i < length(aa); i++) {
		if ('' + aa[i] !== '' + bb[i])
			return false;
	}
	return true;
}

function normalize_sec(req_enc, req_key, band) {
	let e = trim('' + (req_enc || 'sae-mixed'));
	let k = trim('' + (req_key || ''));
	if (e == 'none' || length(k) < 8)
		return { enc: 'none', key: '' };
	if (!(e in [ 'sae-mixed', 'sae', 'psk2', 'psk-mixed', 'psk2+ccmp' ]))
		e = 'sae-mixed';
	if (band == '6g' && e != 'sae')
		e = 'sae';
	return { enc: e, key: k };
}

/* Dual-band unification (smart_connect): off unless set, as in zmesh.config */
const smart_connect = (g.smart_connect == '1');
const sfx = g.essid_suffix || '-5G';
const hidden = (g.hidden == '1') ? '1' : '0';
const r11k = (g.roam_11k != '0') ? '1' : '0';
const r11v = (g.roam_11v != '0') ? '1' : '0';
const r11r = (g.roam_11r == '1');
const mdom = trim('' + (g.mobility_domain || '5a4d'));
const ft_ds = (g.ft_over_ds == '1') ? '1' : '0';
const acl_mode = trim('' + (g.acl_mode || 'disabled'));
const raw_acl = g.acl_mac;
const acl_list = (type(raw_acl) == 'array') ? raw_acl : (raw_acl ? [ raw_acl ] : []);

const guest_en = (g.guest_enabled == '1' && length(trim('' + (g.guest_ssid || ''))) > 0);
const guest_ssid = trim('' + (g.guest_ssid || 'ZMesh-Guest'));
const guest_key = trim('' + (g.guest_key || g.guest_passphrase || ''));
const iot_en = (g.iot_enabled == '1' && length(trim('' + (g.iot_ssid || ''))) > 0);
const iot_ssid = trim('' + (g.iot_ssid || 'ZMesh-IoT'));
const iot_key = trim('' + (g.iot_key || g.iot_passphrase || ''));

const all_ifaces = [];
uci.foreach('wireless', 'wifi-iface', (s) => {
	push(all_ifaces, s);
});

const keep_guest = {};
const keep_iot = {};

for (let r in radios) {
	const dev = r.name;
	const band = r.band;

	/* Optional local radio overrides from zmesh node section */
	if (local_ov) {
		const rk = `band_${band}`;
		const ch = trim('' + (local_ov[`${rk}_channel`] || ''));
		const ht = trim('' + (local_ov[`${rk}_htmode`] || ''));
		const txp = trim('' + (local_ov[`${rk}_txpower`] || ''));
		const dis = local_ov[`${rk}_disabled`];
		if (length(ch) > 0)
			set_if_diff(dev, 'channel', ch);
		if (length(ht) > 0 && ht != 'auto')
			set_if_diff(dev, 'htmode', ht);
		if (length(txp) > 0 && txp != 'auto' && +txp > 0)
			set_if_diff(dev, 'txpower', '' + int(+txp));
		else if (txp == 'auto')
			del_if_set(dev, 'txpower');
		if (dis != null)
			set_if_diff(dev, 'disabled', dis == '1' ? '1' : '0');
	}

	/* Find primary LAN AP wifi-iface for this radio */
	let primary = null;
	for (let s in all_ifaces) {
		if (s.device != dev || s.mode != 'ap')
			continue;
		const sn = s['.name'] || '';
		if (index(sn, 'zmesh_guest_') == 0 || index(sn, 'zmesh_iot_') == 0 ||
		    index(sn, 'zmesh_extra_') == 0 || index(sn, 'zmesh_bh_') == 0)
			continue;
		if (s.network && s.network != 'lan')
			continue;
		if (!primary || sn == `default_${dev}`)
			primary = s;
	}

	if (primary) {
		const psec = primary['.name'];
		let t_ssid = ssid;
		let t_enc = enc_raw;
		let t_key = key;
		if (!smart_connect && band == '5g') {
			t_ssid = length(trim('' + (g.ssid_5g || ''))) > 0 ? trim('' + g.ssid_5g) : (ssid + sfx);
			t_enc = length(trim('' + (g.encryption_5g || ''))) > 0 ? trim('' + g.encryption_5g) : enc_raw;
			t_key = (g.key_5g != null && length(trim('' + g.key_5g)) > 0) ? trim('' + g.key_5g) : key;
		} else if (!smart_connect && (band == '5gh' || band == '6g')) {
			const fb5 = length(trim('' + (g.ssid_5g || ''))) > 0 ? trim('' + g.ssid_5g) : (ssid + (band == '6g' ? '-6G' : '-5G2'));
			t_ssid = length(trim('' + (g.ssid_5gh || ''))) > 0 ? trim('' + g.ssid_5gh) : fb5;
			t_enc = length(trim('' + (g.encryption_5gh || ''))) > 0 ? trim('' + g.encryption_5gh) : (g.encryption_5g || enc_raw);
			t_key = (g.key_5gh != null && length(trim('' + g.key_5gh)) > 0) ? trim('' + g.key_5gh) : ((g.key_5g != null && length(trim('' + g.key_5g)) > 0) ? trim('' + g.key_5g) : key);
		}
		const ov_ssid = local_ov ? trim('' + (local_ov.ssid_override || '')) : '';
		if (length(ov_ssid) > 0)
			t_ssid = ov_ssid;
		const sec_cfg = normalize_sec(t_enc, t_key, band);

		set_if_diff(psec, 'ssid', t_ssid);
		set_if_diff(psec, 'encryption', sec_cfg.enc);
		if (sec_cfg.enc == 'none')
			del_if_set(psec, 'key');
		else
			set_if_diff(psec, 'key', sec_cfg.key);
		set_if_diff(psec, 'hidden', hidden);
		set_if_diff(psec, 'ieee80211k', r11k);
		set_if_diff(psec, 'bss_transition', r11v);
		set_if_diff(psec, 'wnm_sleep_mode', r11v);

		if (r11r && sec_cfg.enc != 'none') {
			set_if_diff(psec, 'ieee80211r', '1');
			set_if_diff(psec, 'mobility_domain', length(mdom) == 4 ? mdom : '5a4d');
			set_if_diff(psec, 'ft_over_ds', ft_ds);
			set_if_diff(psec, 'ft_psk_generate_local', '1');
		} else {
			set_if_diff(psec, 'ieee80211r', '0');
		}

		if ((acl_mode == 'allow' || acl_mode == 'deny') && length(acl_list) > 0) {
			set_if_diff(psec, 'macfilter', acl_mode);
			const cur_ml = uci.get('wireless', psec, 'maclist');
			if (!list_eq(cur_ml, acl_list)) {
				save_orig(psec, 'maclist');
				uci.set('wireless', psec, 'maclist', acl_list);
				changed = true;
			}
		} else {
			del_if_set(psec, 'macfilter');
			del_if_set(psec, 'maclist');
		}
	}

	if (guest_en && (band == '2g' || band == '5g')) {
		const gsec = `zmesh_guest_${dev}`;
		keep_guest[gsec] = true;
		if (!uci.get('wireless', gsec)) {
			uci.set('wireless', gsec, 'wifi-iface');
			changed = true;
		}
		const gcfg = normalize_sec(length(guest_key) >= 8 ? 'psk2' : 'none', guest_key, band);
		set_if_diff(gsec, 'device', dev);
		set_if_diff(gsec, 'network', 'lan');
		set_if_diff(gsec, 'mode', 'ap');
		set_if_diff(gsec, 'ssid', guest_ssid);
		set_if_diff(gsec, 'encryption', gcfg.enc);
		if (gcfg.enc == 'none')
			del_if_set(gsec, 'key');
		else
			set_if_diff(gsec, 'key', gcfg.key);
		set_if_diff(gsec, 'isolate', '1');
		set_if_diff(gsec, 'disabled', '0');
	}

	if (iot_en && band == '2g') {
		const isec = `zmesh_iot_${dev}`;
		keep_iot[isec] = true;
		if (!uci.get('wireless', isec)) {
			uci.set('wireless', isec, 'wifi-iface');
			changed = true;
		}
		const icfg = normalize_sec(length(iot_key) >= 8 ? 'psk2' : 'none', iot_key, band);
		set_if_diff(isec, 'device', dev);
		set_if_diff(isec, 'network', 'lan');
		set_if_diff(isec, 'mode', 'ap');
		set_if_diff(isec, 'ssid', iot_ssid);
		set_if_diff(isec, 'encryption', icfg.enc);
		if (icfg.enc == 'none')
			del_if_set(isec, 'key');
		else
			set_if_diff(isec, 'key', icfg.key);
		set_if_diff(isec, 'disabled', '0');
	}
}

for (let s in all_ifaces) {
	const sn = s['.name'] || '';
	if (index(sn, 'zmesh_guest_') == 0 && !keep_guest[sn]) {
		uci.delete('wireless', sn);
		changed = true;
	}
	if (index(sn, 'zmesh_iot_') == 0 && !keep_iot[sn]) {
		uci.delete('wireless', sn);
		changed = true;
	}
}

if (changed) {
	uci.commit('wireless');
	reload_wifi();
}
exit(0);
