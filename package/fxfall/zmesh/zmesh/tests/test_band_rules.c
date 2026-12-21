/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * test_band_rules.c - per-band fronthaul in zmeshd: the fallback rule applied
 * to the init JSON (5G and 6G), its re-resolution after a sync RPC, the WSC
 * M2 marks behind effective_radio_ssid, and the checks on what a sync RPC
 * may set.
 */
#define ZMESHD_NO_MAIN 1
#include "../src/daemon/zmeshd_main.c"

#include <assert.h>

static char g_conf[64];

static void write_conf(const char *body)
{
	FILE *fp = fopen(g_conf, "w");

	assert(fp);
	fputs(body, fp);
	fclose(fp);
}

static void load_conf(struct zmeshd_state *st)
{
	assert(load_json_config(st, st->conf_path));
}

static struct zmeshd_state *new_state(const char *ssid, const char *psk)
{
	struct zmeshd_state *st = zmeshd_state_alloc();

	assert(st);
	(void)snprintf(st->conf_path, sizeof(st->conf_path), "%s", g_conf);
	(void)snprintf(st->intent.ssid, sizeof(st->intent.ssid), "%s", ssid);
	(void)snprintf(st->intent.passphrase, sizeof(st->intent.passphrase), "%s", psk);
	st->intent.akm_mask = parse_encryption_akm("sae-mixed");
	st->roam_cfg.smart_connect = false;
	st->intent.split_band = true;
	st->net.l2_fd = -1;
	st->net.udp_fd = -1;
	return st;
}

static void test_conf_rule(void)
{
	struct zmeshd_state *st = new_state("Home", "pass-2g-1234");

	/* Blank 5G options follow 2.4G: ssid + suffix, the 2.4G key */
	write_conf("{\"smart_connect\": false, \"ssid_5g\": \"\", \"essid_suffix\": \"-5G\","
		   " \"passphrase_5g\": \"\", \"encryption_5g\": \"\", \"ssid_5gh\": \"\","
		   " \"passphrase_5gh\": \"\", \"encryption_5gh\": \"\"}");
	load_conf(st);
	assert(zmesh_intent_band_mask(&st->intent) == ZMESH_RF_5G);
	assert(strcmp(st->intent.ssid_5g, "Home-5G") == 0);
	assert(strcmp(st->intent.passphrase_5g, "pass-2g-1234") == 0);
	assert(strcmp(band_cred_ssid(&st->intent, ZMESH_RF_6G), "Home-5G") == 0);

	/* ssid + suffix longer than 32 bytes: cut before the suffix, not inside a UTF-8 character */
	(void)snprintf(st->intent.ssid, sizeof(st->intent.ssid),
		       "ABCDEFGHIJKLMNOPQRSTUVWXYZabc\xe4\xbd\xa0");
	assert(strlen(st->intent.ssid) == 32U);
	load_conf(st);
	assert(strcmp(st->intent.ssid_5g, "ABCDEFGHIJKLMNOPQRSTUVWXYZabc-5G") == 0);
	(void)snprintf(st->intent.ssid, sizeof(st->intent.ssid),
		       "ABCDEFGHIJKLMNOPQRSTUVWXYZa\xe4\xbd\xa0");
	load_conf(st);
	assert(strcmp(st->intent.ssid_5g, "ABCDEFGHIJKLMNOPQRSTUVWXYZa-5G") == 0);
	(void)snprintf(st->intent.ssid, sizeof(st->intent.ssid), "Home");

	/* Own 6G (UCI ssid_5gh) without a key: the 5G key */
	write_conf("{\"smart_connect\": false, \"ssid_5g\": \"Home-5\", \"essid_suffix\": \"-5G\","
		   " \"passphrase_5g\": \"pass-5g-5678\", \"encryption_5g\": \"sae\","
		   " \"ssid_5gh\": \"Home-6\", \"passphrase_5gh\": \"\", \"encryption_5gh\": \"\"}");
	load_conf(st);
	assert(zmesh_intent_band_mask(&st->intent) == (ZMESH_RF_5G | ZMESH_RF_6G));
	assert(strcmp(st->intent.ssid_5gh, "Home-6") == 0);
	assert(strcmp(st->intent.passphrase_5gh, "pass-5g-5678") == 0);
	assert(st->intent.akm_mask_5gh == parse_encryption_akm("sae"));

	/* 6G equal to 2.4G but not to 5G stays its own (6G falls back to 5G) */
	write_conf("{\"smart_connect\": false, \"ssid_5g\": \"Home-5\", \"essid_suffix\": \"-5G\","
		   " \"passphrase_5g\": \"pass-5g-5678\", \"encryption_5g\": \"\","
		   " \"ssid_5gh\": \"Home\", \"passphrase_5gh\": \"pass-2g-1234\", \"encryption_5gh\": \"\"}");
	load_conf(st);
	assert((zmesh_intent_band_mask(&st->intent) & ZMESH_RF_6G) != 0U);
	assert(strcmp(band_cred_ssid(&st->intent, ZMESH_RF_6G), "Home") == 0);

	/* 6G equal to 5G: nothing of its own */
	write_conf("{\"smart_connect\": false, \"ssid_5g\": \"Home-5\", \"essid_suffix\": \"-5G\","
		   " \"passphrase_5g\": \"pass-5g-5678\", \"encryption_5g\": \"\","
		   " \"ssid_5gh\": \"Home-5\", \"passphrase_5gh\": \"\", \"encryption_5gh\": \"\"}");
	load_conf(st);
	assert(zmesh_intent_band_mask(&st->intent) == ZMESH_RF_5G);

	/* 6G key without an own 6G SSID: not used */
	write_conf("{\"smart_connect\": false, \"ssid_5g\": \"Home-5\", \"passphrase_5g\": \"pass-5g-5678\","
		   " \"encryption_5g\": \"\", \"ssid_5gh\": \"\", \"passphrase_5gh\": \"pass-6g-9012\"}");
	load_conf(st);
	assert(st->intent.passphrase_5gh[0] == '\0');
	assert(zmesh_intent_band_mask(&st->intent) == ZMESH_RF_5G);

	/* Open 5G holds no key; a secured 6G still follows the configured one */
	write_conf("{\"smart_connect\": false, \"ssid_5g\": \"Home-5\", \"passphrase_5g\": \"\","
		   " \"encryption_5g\": \"none\", \"ssid_5gh\": \"Home-6\", \"passphrase_5gh\": \"\","
		   " \"encryption_5gh\": \"sae\"}");
	load_conf(st);
	assert(st->intent.passphrase_5g[0] == '\0');
	assert(strcmp(st->intent.passphrase_5gh, "pass-2g-1234") == 0);

	/* An empty suffix is the default one, as sync-local-wifi and LuCI take it */
	write_conf("{\"smart_connect\": false, \"ssid_5g\": \"\", \"essid_suffix\": \"\", \"passphrase_5g\": \"\","
		   " \"encryption_5g\": \"\", \"ssid_5gh\": \"\"}");
	load_conf(st);
	assert(strcmp(st->intent.ssid_5g, "Home-5G") == 0);

	/* Unification on: no per-band block in the JSON */
	write_conf("{\"smart_connect\": true}");
	load_conf(st);
	assert(zmesh_intent_band_mask(&st->intent) == 0U);

	zmeshd_state_free(st);
	printf("[PASS] band rule: 5G/6G fallbacks, UTF-8 cut, 6G vs 5G, unified\n");
}

/* A sync RPC that changes the 2.4G values carries them to the bands following them */
static void test_sync_rpc_reresolves(void)
{
	struct zmeshd_state *st = new_state("Home", "pass-2g-1234");
	char resp[512];

	write_conf("{\"smart_connect\": false, \"ssid_5g\": \"\", \"essid_suffix\": \"-5G\", \"passphrase_5g\": \"\","
		   " \"encryption_5g\": \"\", \"ssid_5gh\": \"\", \"passphrase_5gh\": \"\","
		   " \"encryption_5gh\": \"\"}");
	load_conf(st);
	rpc_handle_sync(st, "{\"ssid\":\"Office\",\"passphrase\":\"pass-new-0000\"}",
			resp, sizeof(resp));
	assert(strstr(resp, "\"ok\":true"));
	assert(strcmp(st->intent.ssid, "Office") == 0);
	assert(strcmp(st->intent.ssid_5g, "Office-5G") == 0);
	assert(strcmp(st->intent.passphrase_5g, "pass-new-0000") == 0);

	/* 5G values in the RPC win over the configured ones, blank ones follow again */
	rpc_handle_sync(st, "{\"ssid_5g\":\"Own-5\",\"passphrase_5g\":\"pass-5g-rpc0\"}",
			resp, sizeof(resp));
	assert(strcmp(st->intent.ssid_5g, "Own-5") == 0);
	assert(strcmp(st->intent.passphrase_5g, "pass-5g-rpc0") == 0);
	rpc_handle_sync(st, "{\"ssid_5g\":\"\",\"passphrase_5g\":\"\"}", resp, sizeof(resp));
	assert(strcmp(st->intent.ssid_5g, "Office-5G") == 0);
	assert(strcmp(st->intent.passphrase_5g, "pass-new-0000") == 0);

	/* An own 5G key is kept */
	write_conf("{\"smart_connect\": false, \"ssid_5g\": \"\", \"essid_suffix\": \"-5G\", \"passphrase_5g\": \"pass-5g-5678\","
		   " \"encryption_5g\": \"\", \"ssid_5gh\": \"\", \"passphrase_5gh\": \"\","
		   " \"encryption_5gh\": \"\"}");
	load_conf(st);
	rpc_handle_sync(st, "{\"ssid\":\"Office2\"}", resp, sizeof(resp));
	assert(strcmp(st->intent.ssid_5g, "Office2-5G") == 0);
	assert(strcmp(st->intent.passphrase_5g, "pass-5g-5678") == 0);

	zmeshd_state_free(st);
	printf("[PASS] sync RPC: 5G values following 2.4G follow the new ones\n");
}

/* M2 marks: what effective_radio_ssid reports for a node's radios without an SSID */
static void test_wsc_marks(void)
{
	struct zmeshd_state *st = new_state("Home", "pass-2g-1234");
	struct zmesh_intent_ir m2i[2];
	struct zmesh_radio_ir r5, r6;
	uint8_t m2rf[2];
	size_t n;

	write_conf("{\"smart_connect\": false, \"ssid_5g\": \"Home-5\", \"essid_suffix\": \"-5G\","
		   " \"passphrase_5g\": \"pass-5g-5678\", \"encryption_5g\": \"\","
		   " \"ssid_5gh\": \"Home-6\", \"passphrase_5gh\": \"\", \"encryption_5gh\": \"\"}");
	load_conf(st);
	st->node_count = 1U;
	memset(&st->nodes[0], 0, sizeof(st->nodes[0]));
	st->nodes[0].al_mac[0] = 0x02;
	st->nodes[0].al_mac[5] = 0x01;
	memset(&r5, 0, sizeof(r5));
	memset(&r6, 0, sizeof(r6));
	r5.band = 1U;
	r6.band = 2U;

	/* Per-band agent, 5G+6G M1: each band its own */
	n = zmesh_wsc_m2_plan(&st->intent, ZMESH_RF_5G | ZMESH_RF_6G,
			      ZMESH_EXT_CAP_WSC_PER_BAND, m2i, m2rf);
	assert(n == 2U);
	wsc_note_band_creds(st, 0U, m2i, m2rf, n);
	assert(strcmp(effective_radio_ssid(st, &st->nodes[0], &r5), "Home-5") == 0);
	assert(strcmp(effective_radio_ssid(st, &st->nodes[0], &r6), "Home-6") == 0);

	/* Per-band agent, tri-band M1 with three different sets: 6G rides with
	 * the 5G TLV, so its 6G radio runs Home-5 */
	n = zmesh_wsc_m2_plan(&st->intent, ZMESH_RF_2G | ZMESH_RF_5G | ZMESH_RF_6G,
			      ZMESH_EXT_CAP_WSC_PER_BAND, m2i, m2rf);
	assert(n == 2U);
	wsc_note_band_creds(st, 0U, m2i, m2rf, n);
	assert(strcmp(effective_radio_ssid(st, &st->nodes[0], &r5), "Home-5") == 0);
	assert(strcmp(effective_radio_ssid(st, &st->nodes[0], &r6), "Home-5") == 0);

	/* Older agent, tri-band M1: one TLV, every radio runs the 2.4G SSID */
	n = zmesh_wsc_m2_plan(&st->intent, ZMESH_RF_2G | ZMESH_RF_5G | ZMESH_RF_6G,
			      0U, m2i, m2rf);
	assert(n == 1U);
	wsc_note_band_creds(st, 0U, m2i, m2rf, n);
	assert(strcmp(effective_radio_ssid(st, &st->nodes[0], &r5), "Home") == 0);
	assert(strcmp(effective_radio_ssid(st, &st->nodes[0], &r6), "Home") == 0);

	/* A node this unit never configured over WSC: unknown */
	st->node_count = 2U;
	memset(&st->nodes[1], 0, sizeof(st->nodes[1]));
	st->nodes[1].al_mac[0] = 0x02;
	st->nodes[1].al_mac[5] = 0x02;
	st->node_wsc_rf[1] = 0U;
	assert(effective_radio_ssid(st, &st->nodes[1], &r5)[0] == '\0');
	assert(effective_radio_ssid(st, &st->nodes[1], &r6)[0] == '\0');

	/* 5G+6G M1 from an agent without per-band WSC: one TLV with the 5G values */
	n = zmesh_wsc_m2_plan(&st->intent, ZMESH_RF_5G | ZMESH_RF_6G, 0U, m2i, m2rf);
	assert(n == 1U && strcmp(m2i[0].ssid, "Home-5") == 0);
	wsc_note_band_creds(st, 0U, m2i, m2rf, n);
	assert(strcmp(effective_radio_ssid(st, &st->nodes[0], &r5), "Home-5") == 0);
	/* its 6G radio got the 5G SSID, not the 6G one */
	assert(strcmp(effective_radio_ssid(st, &st->nodes[0], &r6), "Home-5") == 0);

	/* This unit's own radios */
	assert(strcmp(effective_radio_ssid(st, NULL, &r6), "Home-6") == 0);

	/* Several RF Bands bits but none of 2.4G/5G/6G: still one TLV */
	n = zmesh_wsc_m2_plan(&st->intent, 0x18U, ZMESH_EXT_CAP_WSC_PER_BAND, m2i, m2rf);
	assert(n == 1U && m2rf[0] == 0x18U);

	zmeshd_state_free(st);
	printf("[PASS] WSC marks: per-band agents, one-TLV agents, 6G with 5G, no WSC\n");
}

/* A sync RPC never sets a key hostapd would refuse */
static void test_sync_rpc_key_check(void)
{
	struct zmeshd_state *st = new_state("Home", "pass-2g-1234");
	char resp[512];

	write_conf("{\"smart_connect\": true}");
	rpc_handle_sync(st, "{\"ssid\":\"Other\",\"passphrase\":\"short\"}", resp, sizeof(resp));
	assert(strstr(resp, "\"error\"") && strstr(resp, "-32602"));
	assert(strcmp(st->intent.ssid, "Home") == 0);
	assert(strcmp(st->intent.passphrase, "pass-2g-1234") == 0);
	rpc_handle_sync(st, "{\"passphrase\":\"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdeg\"}",
			resp, sizeof(resp));
	assert(strstr(resp, "\"error\""));
	/* 70 hex digits: too long, not taken as its first 64 */
	rpc_handle_sync(st, "{\"passphrase\":\"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef012345\"}",
			resp, sizeof(resp));
	assert(strstr(resp, "\"error\""));
	assert(strcmp(st->intent.passphrase, "pass-2g-1234") == 0);
	rpc_handle_sync(st, "{\"passphrase\":\"0123456789abcdef0123456789abcdef0123456789abcdef0123456789ABCDEF\"}",
			resp, sizeof(resp));
	assert(strstr(resp, "\"ok\":true"));
	assert(strlen(st->intent.passphrase) == 64U);
	rpc_handle_sync(st, "{\"passphrase_5g\":\"short\"}", resp, sizeof(resp));
	assert(strstr(resp, "\"error\""));
	assert(wpa_key_ok("12345678") && !wpa_key_ok("1234567") && !wpa_key_ok(""));
	zmeshd_state_free(st);
	printf("[PASS] sync RPC: short or malformed keys refused\n");
}

/* role=auto configures no agent: no Renew, no module controller role */
static void test_role_auto(void)
{
	struct zmeshd_state *st = new_state("Home", "pass-2g-1234");
	struct zmesh_mod_host_api host;
	uint16_t mid;

	st->net.l2_fd = open("/dev/null", O_WRONLY);
	assert(st->net.l2_fd >= 0);
	st->role = ZMESH_ROLE_AUTO;
	mid = st->mid_seq;
	(void)broadcast_autocfg_renew(st);
	assert(st->mid_seq == mid);
	build_host_api(st, &host);
	assert(!host.is_controller);
	st->role = ZMESH_ROLE_CONTROLLER;
	(void)broadcast_autocfg_renew(st);
	assert(st->mid_seq == (uint16_t)(mid + 2U));
	build_host_api(st, &host);
	assert(host.is_controller);
	(void)close(st->net.l2_fd);
	st->net.l2_fd = -1;
	zmeshd_state_free(st);
	printf("[PASS] role=auto: no Renew, not a controller to modules\n");
}

int main(void)
{
	(void)snprintf(g_conf, sizeof(g_conf), "/tmp/zmesh-band-rules.%d.json", (int)getpid());
	test_conf_rule();
	test_sync_rpc_reresolves();
	test_wsc_marks();
	test_sync_rpc_key_check();
	test_role_auto();
	(void)unlink(g_conf);
	printf("test_band_rules: all passed\n");
	return 0;
}
