#!/usr/bin/env ucode
'use strict';
/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * Give the local LAN APs their default Wi-Fi names again. Run by the FTTR
 * unbind (zmesh-agent --fttr-unbind): the unbound unit becomes a standalone
 * router and must not keep broadcasting the controller's SSID, a network of
 * the same name that has no uplink.
 *
 * The default name is the one a freshly flashed unit gets
 * (wifi-scripts mac80211.uc): board.json wlan.defaults, else ZWRT-<BAND>
 * of the radio's band (ZWRT-2G, ZWRT-5G, ZWRT-6G).
 *
 * Encryption and key are never weakened. With --keep-from <dir>, the
 * encryption and key of each LAN AP are taken from <dir>/wireless (the
 * config as it was before the unbind restored its backup), so a restored
 * open pre-adoption AP gets its secured setting back. Only the names change.
 *
 * A Mesh profile in use (any ssid but the untouched 'ZMesh' default) gets the same per-band
 * names and the APs' keys, so a controller start (sync-local-wifi) does not
 * put the old names or another key back. The unchanged default profile
 * ('ZMesh', no key) is left alone. Saved user values (zmesh_orig_ssid) get
 * the default name too, for a later Mesh-off restore.
 *
 * Commits only; the caller reloads Wi-Fi.
 */
import { cursor } from 'uci';
import { readfile } from 'fs';

const confdir = getenv('ZMESH_UCI_CONFDIR');
const uci = confdir ? cursor(confdir) : cursor();
const ZMESH_UNSET = '__unset__';

let keep_dir = null;
for (let i = 0; i < length(ARGV); i++)
	if (ARGV[i] == '--keep-from' && i + 1 < length(ARGV))
		keep_dir = ARGV[i + 1];

if (!uci.load('wireless'))
	exit(0);

let board = null;
try {
	board = json(readfile(getenv('ZMESH_BOARD_JSON') || '/etc/board.json') || 'null');
} catch (e) {
	board = null;
}

/* Same rule as mac80211.uc */
function default_ssid(band) {
	const d = board?.wlan?.defaults;
	let def = null;
	if (d) {
		def = d.ssids?.[band]?.ssid ? d.ssids[band] : d.ssids?.all;
		if (!d.country && band != '2g')
			def = null;
	}
	return def?.ssid || `ZWRT-${uc(band)}`;
}

/* Radios: wireless band for the name, zmesh profile slot as sync-local-wifi */
const radios = [];
const radio_of = {};
let seen_5g = false;
uci.foreach('wireless', 'wifi-device', (s) => {
	const name = s['.name'];
	if (!name)
		return;
	let band = lc('' + (s.band || ''));
	if (!length(band)) {
		const hw = lc('' + (s.hwmode || ''));
		band = (hw == '11a' || +(s.channel || 0) >= 36) ? '5g' : '2g';
	}
	let slot = band;
	if (band == '5g') {
		if (seen_5g)
			slot = '5gh';
		seen_5g = true;
	}
	const r = { name, band, slot, ssid: default_ssid(band), ap: null };
	push(radios, r);
	radio_of[name] = r;
});

let keep = null;
if (keep_dir) {
	const k = cursor(keep_dir);
	if (k.load('wireless'))
		keep = k;
}

function lan_ap(s) {
	const sn = s['.name'] || '';
	if (index(sn, 'zmesh_') == 0 || s.zmesh_managed == '1')
		return false;
	if ((s.mode || 'ap') != 'ap')
		return false;
	if (s.network && s.network != 'lan')
		return false;
	return !!radio_of[s.device];
}

function set_if_diff(conf, sec, opt, val) {
	if (('' + (uci.get(conf, sec, opt) ?? '')) === ('' + val))
		return false;
	uci.set(conf, sec, opt, '' + val);
	return true;
}

const aps = [];
uci.foreach('wireless', 'wifi-iface', (s) => {
	if (lan_ap(s))
		push(aps, s);
});

let wl_changed = false;
for (let s in aps) {
	const sn = s['.name'];
	const r = radio_of[s.device];

	/*
	 * Security as it was before the unbind, when that AP was there and
	 * secured; an open one never replaces what the restore brought back
	 */
	const old = keep ? keep.get_all('wireless', sn) : null;
	if (old && old['.type'] == 'wifi-iface' && old.device == s.device &&
	    length('' + (old.encryption || '')) && old.encryption != 'none' &&
	    length('' + (old.key || '')) >= 8) {
		wl_changed = set_if_diff('wireless', sn, 'encryption', old.encryption) || wl_changed;
		wl_changed = set_if_diff('wireless', sn, 'key', old.key) || wl_changed;
	}

	wl_changed = set_if_diff('wireless', sn, 'ssid', r.ssid) || wl_changed;
	if (s.zmesh_orig_ssid != null && s.zmesh_orig_ssid != ZMESH_UNSET)
		wl_changed = set_if_diff('wireless', sn, 'zmesh_orig_ssid', r.ssid) || wl_changed;

	/* First LAN AP of the radio, preferring default_<radio>, feeds the profile */
	if (!r.ap || sn == `default_${r.name}`)
		r.ap = sn;
}

if (wl_changed)
	uci.commit('wireless');

/* Mesh profile */
if (!uci.load('zmesh'))
	exit(0);
const g = uci.get_all('zmesh', 'global');
if (!g)
	exit(0);
/* Untouched package default as sync-local-wifi sees it: never taken over */
const pssid = trim('' + (g.ssid || ''));
const pkey = trim('' + (g.passphrase || g.key || ''));
if (!length(pssid) || (pssid == 'ZMesh' && !length(pkey)))
	exit(0);

function slot_radio(slots) {
	for (let r in radios)
		if (r.slot in slots)
			return r;
	return null;
}

/* Secured AP of radio r: { enc, key }, or null */
function ap_sec(r) {
	if (!r?.ap)
		return null;
	const enc = '' + (uci.get('wireless', r.ap, 'encryption') || '');
	const key = '' + (uci.get('wireless', r.ap, 'key') || '');
	if (!length(enc) || enc == 'none' || length(key) < 8)
		return null;
	return { enc, key };
}

let zm_changed = false;
const r2 = slot_radio([ '2g' ]) || radios[0];
const r5 = slot_radio([ '5g' ]);
const r5h = slot_radio([ '5gh', '6g' ]);

if (r2) {
	zm_changed = set_if_diff('zmesh', 'global', 'ssid', r2.ssid) || zm_changed;
	const sec = ap_sec(r2);
	if (sec) {
		zm_changed = set_if_diff('zmesh', 'global', 'passphrase', sec.key) || zm_changed;
		zm_changed = set_if_diff('zmesh', 'global', 'encryption', sec.enc) || zm_changed;
		if (g.key != null) {
			uci.delete('zmesh', 'global', 'key');
			zm_changed = true;
		}
	}
}
for (let b in [ [ r5, '_5g' ], [ r5h, '_5gh' ] ]) {
	const r = b[0], sfx = b[1];
	if (!r)
		continue;
	zm_changed = set_if_diff('zmesh', 'global', `ssid${sfx}`, r.ssid) || zm_changed;
	const sec = ap_sec(r);
	if (sec) {
		zm_changed = set_if_diff('zmesh', 'global', `key${sfx}`, sec.key) || zm_changed;
		zm_changed = set_if_diff('zmesh', 'global', `encryption${sfx}`, sec.enc) || zm_changed;
		if (g[`passphrase${sfx}`] != null) {
			/* It would win over key${sfx} */
			uci.delete('zmesh', 'global', `passphrase${sfx}`);
			zm_changed = true;
		}
	}
}
/* One name for all bands would hide the per-band defaults */
if (g.smart_connect == '1')
	zm_changed = set_if_diff('zmesh', 'global', 'smart_connect', '0') || zm_changed;

if (zm_changed)
	uci.commit('zmesh');
exit(0);
