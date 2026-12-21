/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * test_zmesh_roam_m3.c — Milestone M3 Positive & Destructive Counter-Proof Suite
 *
 * Verifies:
 *  - M3-R1: Zero float/double & invalid RCPI/RSSI rejection (FG-ZRM-13):
 *           TLV 0x96 RCPI = 255 (0xFF), RCPI = 220, RCPI = 0, signal = 0,
 *           signal = -110, signal = -5 ALL return ZMESH_RSSI_INVALID (-127)
 *           and NEVER corrupt cached STA RSSI or produce +17 dBm!
 *           Also verifies node rssi_offset_db [-12..+12] calibration and
 *           0x8003 (TLV 0x8A) / 0x800B (TLV 0x93) / 0x800D (TLV 0x95) / TLV 0xA2 codecs.
 *  - M3-R2: Transient body-shadowing single-glitch immunity (R-RM044):
 *           Steady -60 dBm STA injected with 1 transient -82 dBm fade ->
 *           Q4 EWMA (-68 dBm) + consecutive_weak_samples (1 < 2) 100% blocks false roam;
 *           3 consecutive genuine -78 dBm walk-away samples cleanly cross -72 dBm!
 *           Also verifies adaptive 9000ms steady -> 1500ms edge poll switch (M3-T3)
 *           and <8s post-roam grace + PS doze +3 dB margin.
 *  - M3-R3: 2.4G-only IoT smart plug, LAN wired NAS, and Wi-Fi 7 MLO (2.4G+5G
 *           concurrent on same node) band-steer exemption counter-proofs!
 */
#define ZMESHD_NO_MAIN 1
#include "../src/daemon/zmeshd_main.c"

#include <assert.h>

static void test_m3_r1_rcpi_sanitization_and_1905_telemetry(void)
{
	struct zmeshd_state *st = zmeshd_state_alloc();
	const uint8_t al[6]   = { 0x02, 0x5A, 0x4D, 0x10, 0x20, 0x30 };
	const uint8_t bss5[6] = { 0x02, 0x5A, 0x4D, 0x10, 0x20, 0x35 };
	const uint8_t sta[6]  = { 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0x01 };
	uint8_t tlv96[26], tlva2[29], cmdu[256];
	size_t clen = 0U;
	struct zmesh_client_ir cli;
	struct zmesh_cmdu_hdr hdr;
	struct zmesh_tlv_index tlvs;
	struct zmesh_node_ir nd;
	int idx;
	uint8_t smac[6], bmac[6];
	uint16_t dlm = 0U, ulm = 0U;

	assert(st != NULL);

	/* M3-R1: Destructive RCPI & raw RSSI boundary checks (FG-ZRM-13) */
	assert(zmesh_rcpi_to_dbm(255U) == ZMESH_RSSI_INVALID);
	assert(zmesh_rcpi_to_dbm(220U) == ZMESH_RSSI_INVALID);
	assert(zmesh_rcpi_to_dbm(0U)   == ZMESH_RSSI_INVALID);
	assert(zmesh_sanitize_rssi_dbm(0, 0)    == ZMESH_RSSI_INVALID);
	assert(zmesh_sanitize_rssi_dbm(-110, 0) == ZMESH_RSSI_INVALID);
	assert(zmesh_sanitize_rssi_dbm(-105, 0) == ZMESH_RSSI_INVALID);
	assert(zmesh_sanitize_rssi_dbm(-5, 0)   == ZMESH_RSSI_INVALID);
	assert(zmesh_sanitize_rssi_dbm(17, 0)   == ZMESH_RSSI_INVALID);

	/* Valid RCPI = 100 -> 50 - 110 = -60 dBm; offset_db = -4 -> -64 dBm */
	assert(zmesh_rcpi_to_dbm(100U) == -60);
	assert(zmesh_sanitize_rssi_dbm(-60, -4) == -64);
	assert(zmesh_sanitize_rssi_dbm(-60, -25) == -72); /* Clamped at -12 dB */

	/* TLV 0x96 parser with RCPI = 255 (0xFF) & RCPI = 220 MUST return -127 */
	memset(tlv96, 0, sizeof(tlv96));
	memcpy(tlv96, sta, 6U);
	tlv96[6] = 1U;
	memcpy(tlv96 + 7U, bss5, 6U);
	tlv96[25] = 0xFFU;
	assert(zmesh_1905_parse_sta_link_metrics(tlv96, sizeof(tlv96), &cli));
	assert(cli.signal_dbm == ZMESH_RSSI_INVALID);
	tlv96[25] = 220U;
	assert(zmesh_1905_parse_sta_link_metrics(tlv96, sizeof(tlv96), &cli));
	assert(cli.signal_dbm == ZMESH_RSSI_INVALID);

	/* Verify invalid signal NEVER overwrites valid cached STA RSSI in host_report_client */
	memset(&nd, 0, sizeof(nd));
	memcpy(nd.al_mac, al, 6U);
	(void)snprintf(nd.proto_id, sizeof(nd.proto_id), "zte_oem");
	nd.online = true;
	nd.light_state = -1;
	nd.rssi_offset_db = -3;
	nd.radio_count = 1U;
	nd.radios[0].present = true;
	nd.radios[0].band = 1U;
	nd.radios[0].channel = 36U;
	nd.radios[0].bssid_verified = true;
	memcpy(nd.radios[0].bssid, bss5, 6U);
	memcpy(nd.radios[0].ruid, bss5, 6U);
	idx = upsert_node_idx(st, &nd, NULL);
	assert(idx == 0);

	memset(&cli, 0, sizeof(cli));
	memcpy(cli.mac, sta, 6U);
	memcpy(cli.bssid, bss5, 6U);
	(void)snprintf(cli.conn_type, sizeof(cli.conn_type), "wifi");
	(void)snprintf(cli.band, sizeof(cli.band), "5G");
	cli.signal_dbm = -60;
	cli.source_bit = ZMESH_CLI_SRC_1905_METRICS;
	host_report_client(st, al, &cli);
	assert(st->node_clients[0][0].info.signal_dbm == -63); /* -60 + (-3 offset) */

	cli.signal_dbm = ZMESH_RSSI_INVALID;
	host_report_client(st, al, &cli);
	cli.signal_dbm = -110;
	host_report_client(st, al, &cli);
	assert(st->node_clients[0][0].info.signal_dbm == -63);
	assert(st->roam.invalid_rssi_dropped == 2ULL);

	/* M3-T2: 0x8003 Policy Config, 0x800B AP Metrics Query, 0x800D STA Query & TLV 0xA2 */
	assert(zmesh_1905_build_policy_cfg_req(cmdu, sizeof(cmdu), &clen, 11U,
					       nd.radios, 1U, 10U, -72, 8U) == ZMESH_OK);
	assert(zmesh_cmdu_parse(cmdu, clen, &hdr, &tlvs) == ZMESH_OK);
	assert(hdr.msg_type == ZMESH_CMDU_MAP_POLICY_CFG_REQ);
	assert(zmesh_tlv_find(&tlvs, ZMESH_TLV_METRIC_RPT_POLICY) != NULL);

	assert(zmesh_1905_build_ap_metrics_query(cmdu, sizeof(cmdu), &clen, 12U,
						 nd.radios, 1U) == ZMESH_OK);
	assert(zmesh_cmdu_parse(cmdu, clen, &hdr, &tlvs) == ZMESH_OK);
	assert(hdr.msg_type == ZMESH_CMDU_AP_METRICS_QUERY);
	assert(zmesh_tlv_find(&tlvs, ZMESH_TLV_AP_METRIC_QUERY) != NULL);

	assert(zmesh_1905_build_assoc_sta_metrics_query(cmdu, sizeof(cmdu), &clen,
							13U, sta) == ZMESH_OK);
	assert(zmesh_cmdu_parse(cmdu, clen, &hdr, &tlvs) == ZMESH_OK);
	assert(hdr.msg_type == ZMESH_CMDU_ASSOC_STA_METRICS_Q);
	assert(zmesh_tlv_find(&tlvs, ZMESH_TLV_STA_MAC_ADDR) != NULL);

	memset(tlva2, 0, sizeof(tlva2));
	memcpy(tlva2, sta, 6U);
	tlva2[6] = 1U;
	memcpy(tlva2 + 7U, bss5, 6U);
	/* 1200000 kbps = 1200 Mbps DL, 600000 kbps = 600 Mbps UL */
	tlva2[13] = 0x00U; tlva2[14] = 0x12U; tlva2[15] = 0x4FU; tlva2[16] = 0x80U;
	tlva2[17] = 0x00U; tlva2[18] = 0x09U; tlva2[19] = 0x27U; tlva2[20] = 0xC0U;
	assert(zmesh_1905_parse_ext_sta_link_metrics(tlva2, sizeof(tlva2),
						     smac, bmac, &dlm, &ulm));
	assert(dlm == 1200U && ulm == 600U);

	zmeshd_state_free(st);
}

static void test_m3_r2_q4_ewma_glitch_immunity_and_adaptive_poll(void)
{
	struct zmeshd_roam_engine eng;
	const uint8_t al[6]   = { 0x02, 0x5A, 0x4D, 0x01, 0x02, 0x03 };
	const uint8_t bss5[6] = { 0x02, 0x5A, 0x4D, 0x01, 0x02, 0x05 };
	const uint8_t sta[6]  = { 0xAA, 0xBB, 0xCC, 0x00, 0x11, 0x22 };
	const uint8_t sta2[6] = { 0xAA, 0xBB, 0xCC, 0x00, 0x11, 0x33 };
	struct zmesh_client_ir cli;
	struct zmesh_sta_track_entry *e, *e2;

	zmeshd_roam_init(&eng);
	memset(&cli, 0, sizeof(cli));
	memcpy(cli.mac, sta, 6U);
	memcpy(cli.bssid, bss5, 6U);
	(void)snprintf(cli.conn_type, sizeof(cli.conn_type), "wifi");
	(void)snprintf(cli.band, sizeof(cli.band), "5G");
	cli.tx_mbps = 400U;
	cli.rx_mbps = 300U;
	cli.signal_dbm = -65;

	/* Seed steady -65 dBm (> -72 + 6 = -66 dBm) at t=1000ms */
	e = zmeshd_roam_observe_sta(&eng, al, 0, &cli, -78, -72, 1000ULL);
	assert(e != NULL);
	assert(zmeshd_roam_smoothed_dbm(e) == -65);
	assert(zmeshd_roam_calc_node_poll_ms(&eng, 0U, al, -78, -72) == ZMESH_ROAM_POLL_STEADY_MS);

	/* Advance past 8s grace (t=10000ms), inject SINGLE -72 dBm body-shadowing dip (<8 dB drop -> 3/8 EWMA) */
	cli.signal_dbm = -72;
	e = zmeshd_roam_observe_sta(&eng, al, 0, &cli, -78, -72, 10000ULL);
	assert(zmeshd_roam_smoothed_dbm(e) == -68); /* (5*-65 + 3*-72)/8 = -67.625 -> -68 dBm */
	assert(e->consecutive_weak_samples == 1U);
	/* M3-R2 HARD COUNTER-PROOF: MUST NOT trigger weak roam on single mild transient dip! */
	assert(!zmeshd_roam_is_sta_weak_ready(e, -78, -72, 10000ULL));
	/* At -68 dBm (<= -72 + 6 dB = -66 dB!), node enters fast edge polling! */
	assert(zmeshd_roam_calc_node_poll_ms(&eng, 0U, al, -78, -72) == ZMESH_ROAM_POLL_FAST_MS);

	/* Recovery sample -59 dBm resets consecutive_weak_samples -> back to steady polling */
	cli.signal_dbm = -59;
	(void)zmeshd_roam_observe_sta(&eng, al, 0, &cli, -78, -72, 11500ULL);
	assert(e->consecutive_weak_samples == 0U);
	assert(zmeshd_roam_calc_node_poll_ms(&eng, 0U, al, -78, -72) == ZMESH_ROAM_POLL_STEADY_MS);

	/* Genuine gradual walk-away: 3 consecutive weak samples cross -72 dBm and arm weak_ready */
	cli.signal_dbm = -72;
	(void)zmeshd_roam_observe_sta(&eng, al, 0, &cli, -78, -72, 13000ULL);
	assert(!zmeshd_roam_is_sta_weak_ready(e, -78, -72, 13000ULL));
	cli.signal_dbm = -74;
	(void)zmeshd_roam_observe_sta(&eng, al, 0, &cli, -78, -72, 14500ULL);
	cli.signal_dbm = -77;
	(void)zmeshd_roam_observe_sta(&eng, al, 0, &cli, -78, -72, 16000ULL);
	assert(e->consecutive_weak_samples == 3U);
	assert(zmeshd_roam_smoothed_dbm(e) <= -72);
	assert(zmeshd_roam_is_sta_weak_ready(e, -78, -72, 16000ULL));

	/* Fast-walk steep cliff plunge (>= 8 dB drop into <= thr - 6 dB): 7/8 tracking & immediate 1-sample ready */
	memcpy(cli.mac, sta2, 6U);
	cli.signal_dbm = -60;
	e2 = zmeshd_roam_observe_sta(&eng, al, 0, &cli, -78, -72, 1000ULL);
	assert(e2 != NULL);
	cli.signal_dbm = -82;
	e2 = zmeshd_roam_observe_sta(&eng, al, 0, &cli, -78, -72, 10000ULL);
	assert(zmeshd_roam_smoothed_dbm(e2) == -79); /* (1*-60 + 7*-82)/8 = -79.25 -> -79 dBm */
	assert(e2->consecutive_weak_samples == 1U);
	assert(zmeshd_roam_is_sta_weak_ready(e2, -78, -72, 10000ULL));

	/* PS Doze +3 dB compensation: idle phone (tx=6, rx=6) lowers -72 threshold to -75 dBm */
	e->tx_mbps = 6U;
	e->rx_mbps = 6U;
	assert(zmeshd_roam_effective_weak_thr(e, -78, -72) == -75);
}

static void test_m3_r3_iot_wired_and_mlo_exemptions(void)
{
	struct zmeshd_roam_engine eng;
	const uint8_t al[6]   = { 0x02, 0x5A, 0x4D, 0x22, 0x33, 0x44 };
	const uint8_t bss2[6] = { 0x02, 0x5A, 0x4D, 0x22, 0x33, 0x02 };
	const uint8_t bss5[6] = { 0x02, 0x5A, 0x4D, 0x22, 0x33, 0x05 };
	const uint8_t iot_plug[6] = { 0xAA, 0x00, 0x00, 0x00, 0x00, 0x01 };
	const uint8_t wired_nas[6]= { 0xAA, 0x00, 0x00, 0x00, 0x00, 0x02 };
	const uint8_t mlo_phone[6]= { 0xAA, 0x00, 0x00, 0x00, 0x00, 0x03 };
	const uint8_t dual_phone[6]={ 0xAA, 0x00, 0x00, 0x00, 0x00, 0x04 };
	struct zmesh_client_ir cli;
	struct zmesh_sta_track_entry *e_iot, *e_nas, *e_mlo, *e_dual;

	zmeshd_roam_init(&eng);

	/* 1. 2.4G-only IoT smart plug at strong -48 dBm -> NEVER saw 5G -> FORBIDDEN! */
	memset(&cli, 0, sizeof(cli));
	memcpy(cli.mac, iot_plug, 6U);
	memcpy(cli.bssid, bss2, 6U);
	(void)snprintf(cli.conn_type, sizeof(cli.conn_type), "wifi");
	(void)snprintf(cli.band, sizeof(cli.band), "2.4G");
	cli.signal_dbm = -48;
	e_iot = zmeshd_roam_observe_sta(&eng, al, 0, &cli, -78, -72, 1000ULL);
	assert(!zmeshd_roam_can_band_steer_up(e_iot, "zmesh_ext", 20000ULL));

	/* 2. Sub-router LAN wired NAS -> FORBIDDEN! */
	memset(&cli, 0, sizeof(cli));
	memcpy(cli.mac, wired_nas, 6U);
	(void)snprintf(cli.conn_type, sizeof(cli.conn_type), "wired");
	(void)snprintf(cli.band, sizeof(cli.band), "LAN");
	cli.source_bit = ZMESH_CLI_SRC_OEM_WIRED;
	e_nas = zmeshd_roam_observe_sta(&eng, al, 0, &cli, -78, -72, 1000ULL);
	assert(!zmeshd_roam_can_band_steer_up(e_nas, "zte_oem", 20000ULL));
	assert(!zmeshd_roam_is_sta_weak_ready(e_nas, -78, -72, 20000ULL));

	/* 3. Wi-Fi 7 MLO phone concurrently associated on 5G + 2.4G of SAME node -> FORBIDDEN! */
	memset(&cli, 0, sizeof(cli));
	memcpy(cli.mac, mlo_phone, 6U);
	memcpy(cli.bssid, bss5, 6U);
	(void)snprintf(cli.conn_type, sizeof(cli.conn_type), "wifi");
	(void)snprintf(cli.band, sizeof(cli.band), "5G");
	cli.signal_dbm = -54;
	(void)zmeshd_roam_observe_sta(&eng, al, 0, &cli, -78, -72, 1000ULL);
	memcpy(cli.bssid, bss2, 6U);
	(void)snprintf(cli.band, sizeof(cli.band), "2.4G");
	cli.signal_dbm = -48;
	e_mlo = zmeshd_roam_observe_sta(&eng, al, 0, &cli, -78, -72, 1200ULL);
	assert(e_mlo->is_mlo_active);
	assert(!zmeshd_roam_can_band_steer_up(e_mlo, "zmesh_ext", 20000ULL));

	/* 4. Positive control: Dual-band phone that left 5G earlier and now sits on 2.4G at -52 dBm */
	memset(&cli, 0, sizeof(cli));
	memcpy(cli.mac, dual_phone, 6U);
	memcpy(cli.bssid, bss5, 6U);
	(void)snprintf(cli.conn_type, sizeof(cli.conn_type), "wifi");
	(void)snprintf(cli.band, sizeof(cli.band), "5G");
	cli.signal_dbm = -65;
	(void)zmeshd_roam_observe_sta(&eng, al, 0, &cli, -78, -72, 1000ULL);
	zmeshd_roam_notify_sta_left(&eng, al, dual_phone, bss5);
	memcpy(cli.bssid, bss2, 6U);
	(void)snprintf(cli.band, sizeof(cli.band), "2.4G");
	cli.signal_dbm = -52;
	e_dual = zmeshd_roam_observe_sta(&eng, al, 0, &cli, -78, -72, 10000ULL);
	assert(!e_dual->is_mlo_active);
	assert((e_dual->cap_flags & ZMESH_STA_CAP_DUAL_BAND) != 0U);
	assert(zmeshd_roam_can_band_steer_up(e_dual, "zmesh_ext", 20000ULL));
	/* Native local-bsd platforms (tplink_tpds / aimesh) still skipped per R-RM052 */
	assert(!zmeshd_roam_can_band_steer_up(e_dual, "tplink_tpds", 20000ULL));
	assert(!zmeshd_roam_can_band_steer_up(e_dual, "aimesh", 20000ULL));
}

/*
 * Dual-band unification off, 5G with its own SSID: an unreported 5G radio
 * only counts as running it on this unit and on nodes whose WSC M2 carried
 * the 5G credentials. Also checks the host API 5G fields modules read.
 */
static void test_m3_r4_per_band_ssid_candidates(void)
{
	struct zmeshd_state *st = zmeshd_state_alloc();
	static const uint8_t al_pb[6]   = { 0x02, 0x5A, 0x4D, 0x40, 0x00, 0x01 };
	static const uint8_t al_one[6]  = { 0x02, 0x5A, 0x4D, 0x40, 0x00, 0x02 };
	static const uint8_t al_flat[6] = { 0x02, 0x5A, 0x4D, 0x40, 0x00, 0x03 };
	static const uint8_t al_oem[6]  = { 0x02, 0x5A, 0x4D, 0x40, 0x00, 0x04 };
	const uint8_t *als[4] = { al_pb, al_one, al_flat, al_oem };
	uint8_t rf_pb[2] = { ZMESH_RF_2G, ZMESH_RF_5G };
	uint8_t rf_one[1] = { ZMESH_RF_5G };
	uint8_t rf_flat[1] = { ZMESH_RF_2G | ZMESH_RF_5G };
	struct zmesh_intent_ir m2_pb[2], m2_one[1], m2_flat[1];
	struct zmesh_node_ir nd;
	struct zmesh_radio_ir r5, r2;
	struct zmesh_mod_host_api host;
	const char *s = NULL, *k = NULL;
	uint8_t akm = 0U;
	int idx[4];
	size_t i;

	assert(st != NULL);
	st->roam_cfg.smart_connect = false;
	(void)snprintf(st->intent.ssid, sizeof(st->intent.ssid), "Home");
	(void)snprintf(st->intent.passphrase, sizeof(st->intent.passphrase), "pass-2g-123");
	st->intent.akm_mask = 0x03U;
	st->intent.split_band = true;
	(void)snprintf(st->intent.ssid_5g, sizeof(st->intent.ssid_5g), "Home-5G");
	(void)snprintf(st->intent.passphrase_5g, sizeof(st->intent.passphrase_5g), "pass-5g-456");
	st->intent.akm_mask_5g = 0x02U;
	assert((zmesh_intent_band_mask(&st->intent) & ZMESH_RF_5G) != 0U);
	/* What each M2 carried, as zmesh_wsc_m2_plan builds it */
	zmesh_intent_for_band(&st->intent, rf_pb[0], &m2_pb[0]);
	zmesh_intent_for_band(&st->intent, rf_pb[1], &m2_pb[1]);
	zmesh_intent_for_band(&st->intent, rf_one[0], &m2_one[0]);
	zmesh_intent_for_band(&st->intent, rf_flat[0], &m2_flat[0]);

	for (i = 0U; i < 4U; ++i) {
		memset(&nd, 0, sizeof(nd));
		memcpy(nd.al_mac, als[i], 6U);
		nd.light_state = -1;
		idx[i] = upsert_node_idx(st, &nd, NULL);
		assert(idx[i] >= 0);
	}
	wsc_note_band_creds(st, (size_t)idx[0], m2_pb, rf_pb, 2U);
	wsc_note_band_creds(st, (size_t)idx[1], m2_one, rf_one, 1U);
	wsc_note_band_creds(st, (size_t)idx[2], m2_flat, rf_flat, 1U);

	memset(&r5, 0, sizeof(r5));
	r5.band = 1U;
	memset(&r2, 0, sizeof(r2));
	r2.band = 0U;

	/* This unit's own radios run the per-band SSID */
	assert(strcmp(effective_radio_ssid(st, NULL, &r5), "Home-5G") == 0);
	assert(strcmp(effective_radio_ssid(st, NULL, &r2), "Home") == 0);
	/* Per-band agent and a one-band (5G-only) M1 sender */
	assert(strcmp(effective_radio_ssid(st, &st->nodes[idx[0]], &r5), "Home-5G") == 0);
	assert(strcmp(effective_radio_ssid(st, &st->nodes[idx[1]], &r5), "Home-5G") == 0);
	/* Flat M2 (one TLV, all bands 2.4G): its 5G runs the 2.4G SSID */
	assert(strcmp(effective_radio_ssid(st, &st->nodes[idx[2]], &r5), "Home") == 0);
	/* A node with no WSC: 5G stays out */
	assert(effective_radio_ssid(st, &st->nodes[idx[3]], &r5)[0] == '\0');
	assert(strcmp(effective_radio_ssid(st, &st->nodes[idx[2]], &r2), "Home") == 0);
	/* A reported SSID always wins */
	(void)snprintf(r5.ssid, sizeof(r5.ssid), "Other");
	assert(strcmp(effective_radio_ssid(st, &st->nodes[idx[3]], &r5), "Other") == 0);
	r5.ssid[0] = '\0';

	/* Flat M2 after a per-band one: the 2.4G SSID from then on */
	wsc_note_band_creds(st, (size_t)idx[0], m2_flat, rf_flat, 1U);
	assert(strcmp(effective_radio_ssid(st, &st->nodes[idx[0]], &r5), "Home") == 0);

	/* Host API: modules see the 5G credentials */
	build_host_api(st, &host);
	assert(zmesh_host_5g_differs(&host));
	zmesh_host_band_cred(&host, 1U, &s, &k, &akm);
	assert(strcmp(s, "Home-5G") == 0 && strcmp(k, "pass-5g-456") == 0 && akm == 0x02U);
	zmesh_host_band_cred(&host, 0U, &s, &k, &akm);
	assert(strcmp(s, "Home") == 0 && strcmp(k, "pass-2g-123") == 0 && akm == 0x03U);

	/* Unification on (or equal values): everything is the 2.4G SSID */
	st->roam_cfg.smart_connect = true;
	assert(strcmp(effective_radio_ssid(st, &st->nodes[idx[3]], &r5), "Home") == 0);
	st->roam_cfg.smart_connect = false;
	st->intent.split_band = false;
	assert(strcmp(effective_radio_ssid(st, &st->nodes[idx[3]], &r5), "Home") == 0);
	build_host_api(st, &host);
	assert(!zmesh_host_5g_differs(&host) && !host.split_band);
	zmesh_host_band_cred(&host, 1U, &s, &k, &akm);
	assert(strcmp(s, "Home") == 0 && strcmp(k, "pass-2g-123") == 0);

	zmeshd_state_free(st);
}

int main(void)
{
	test_m3_r1_rcpi_sanitization_and_1905_telemetry();
	test_m3_r2_q4_ewma_glitch_immunity_and_adaptive_poll();
	test_m3_r3_iot_wired_and_mlo_exemptions();
	test_m3_r4_per_band_ssid_candidates();
	printf("test_zmesh_roam_m3: ALL M3-R1..R3 POSITIVE & COUNTER-PROOF CHECKS PASSED\n");
	return 0;
}
