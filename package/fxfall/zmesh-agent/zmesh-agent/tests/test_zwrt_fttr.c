/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * test_zwrt_fttr.c — Counter-proof unit test suite for ZWRT backend,
 *                    IEEE 1905.1 standard TLV/WSC interop, and FTTR Scheme A
 *                    3-layer auto-adoption + Controller Yield + 2PC rollback.
 */
#define _GNU_SOURCE
#include "zmesh_agent.h"
#include "zmesh_backend_zwrt.h"
#include "zmesh_fttr_adopt.h"

#include <assert.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

static void mkdir_p(const char *path)
{
	char tmp[256];
	char *p;

	(void)snprintf(tmp, sizeof(tmp), "%s", path);
	for (p = tmp + 1; *p; ++p) {
		if (*p == '/') {
			*p = '\0';
			(void)mkdir(tmp, 0755);
			*p = '/';
		}
	}
	(void)mkdir(tmp, 0755);
}

static void write_text(const char *path, const char *txt)
{
	FILE *fp = fopen(path, "wb");
	assert(fp != NULL);
	(void)fwrite(txt, 1U, strlen(txt), fp);
	assert(fclose(fp) == 0);
}

static bool file_contains(const char *path, const char *needle)
{
	static char buf[8192];
	FILE *fp = fopen(path, "rb");
	size_t n;

	if (!fp)
		return false;
	n = fread(buf, 1U, sizeof(buf) - 1U, fp);
	fclose(fp);
	buf[n] = '\0';
	return strstr(buf, needle) != NULL;
}

/* Mock /var/run/zte-pond.sock server running in a child process */
static pid_t start_mock_pond(const char *sock_path,
			     const char *status_json,
			     const char *datapath_json)
{
	int srv;
	struct sockaddr_un sun;
	pid_t pid;

	(void)unlink(sock_path);
	srv = socket(AF_UNIX, SOCK_STREAM, 0);
	assert(srv >= 0);
	memset(&sun, 0, sizeof(sun));
	sun.sun_family = AF_UNIX;
	(void)snprintf(sun.sun_path, sizeof(sun.sun_path), "%s", sock_path);
	assert(bind(srv, (struct sockaddr *)&sun, sizeof(sun)) == 0);
	assert(listen(srv, 8) == 0);

	pid = fork();
	assert(pid >= 0);
	if (pid == 0) {
		int handled = 0;
		while (handled < 32) {
			int cfd = accept(srv, NULL, NULL);
			char req[64];
			ssize_t n;
			if (cfd < 0)
				break;
			n = recv(cfd, req, sizeof(req) - 1U, 0);
			if (n > 0) {
				req[n] = '\0';
				if (strncmp(req, "STATUS", 6U) == 0)
					(void)send(cfd, status_json, strlen(status_json), 0);
				else if (strncmp(req, "DATAPATH", 8U) == 0)
					(void)send(cfd, datapath_json, strlen(datapath_json), 0);
			}
			close(cfd);
			handled++;
		}
		close(srv);
		_exit(0);
	}
	close(srv);
	return pid;
}

static void stop_mock_pond(pid_t pid, const char *sock_path)
{
	if (pid > 0) {
		(void)kill(pid, SIGTERM);
		(void)waitpid(pid, NULL, 0);
	}
	(void)unlink(sock_path);
}

static void test_t1_ieee1905_standard_tlvs_and_wsc(void)
{
	static struct zmesh_wsc_session enr, reg;
	static uint8_t m1_cmdu[1536], m2_cmdu[1536];
	size_t m1_len = 0U, m2_len = 0U;
	uint8_t al[6] = { 0x3A, 0xF6, 0xCF, 0x8D, 0x19, 0x13 };
	uint8_t ruid[6] = { 0x3A, 0xF6, 0xCF, 0x8D, 0x19, 0x14 };
	struct zmesh_cmdu_hdr hdr;
	struct zmesh_tlv_index tlvs;
	const struct zmesh_tlv_span *wsc_tlv, *bc_tlv;
	struct zmesh_intent_ir tx_intent, rx_intent;

	/* Counter-proof Bug #1: IEEE 1905.1 Table 6-4 standard TLV IDs */
	assert(ZMESH_TLV_SEARCHED_ROLE       == 0x0DU);
	assert(ZMESH_TLV_AUTOCFG_FREQ_BAND   == 0x0EU);
	assert(ZMESH_TLV_SUPPORTED_ROLE      == 0x0FU);
	assert(ZMESH_TLV_SUPPORTED_FREQ_BAND == 0x10U);
	assert(ZMESH_TLV_WSC                 == 0x11U);
	assert(ZMESH_1905_BAND_6G            == 0x04U);

	/* Counter-proof Bug #2: WSC M1 contains 0x85 Basic Caps + 0x11 WSC TLV + M2 decrypts */
	assert(zmesh_wsc_build_m1_cmdu(&enr, al, ruid, 7U, NULL,
				       m1_cmdu, sizeof(m1_cmdu), &m1_len) == ZMESH_OK);
	assert(zmesh_cmdu_parse(m1_cmdu, m1_len, &hdr, &tlvs) == ZMESH_OK);
	assert(hdr.msg_type == ZMESH_CMDU_AP_AUTOCFG_WSC);
	bc_tlv  = zmesh_tlv_find(&tlvs, ZMESH_TLV_AP_RADIO_BASIC_CAPS);
	wsc_tlv = zmesh_tlv_find(&tlvs, ZMESH_TLV_WSC);
	assert(bc_tlv != NULL && bc_tlv->len >= 9U);
	assert(wsc_tlv != NULL && wsc_tlv->len > 200U);

	/* Registrar parses M1 and produces M2 */
	assert(zmesh_wsc_parse_m1_tlv(wsc_tlv->val, wsc_tlv->len, &reg) == ZMESH_OK);
	memset(&tx_intent, 0, sizeof(tx_intent));
	(void)snprintf(tx_intent.ssid, sizeof(tx_intent.ssid), "ZWRT-FTTR-Mesh");
	(void)snprintf(tx_intent.passphrase, sizeof(tx_intent.passphrase), "SuperSecret2026!");
	tx_intent.akm_mask = ZMESH_AKM_PSK2_SAE;
	assert(zmesh_wsc_build_m2_cmdu(&reg, ruid, &tx_intent, 7U, NULL,
				       m2_cmdu, sizeof(m2_cmdu), &m2_len) == ZMESH_OK);
	assert(zmesh_cmdu_parse(m2_cmdu, m2_len, &hdr, &tlvs) == ZMESH_OK);
	wsc_tlv = zmesh_tlv_find(&tlvs, ZMESH_TLV_WSC);
	assert(wsc_tlv != NULL);
	assert(zmesh_wsc_parse_m2_tlv(&enr, wsc_tlv->val, wsc_tlv->len, &rx_intent) == ZMESH_OK);
	assert(strcmp(rx_intent.ssid, "ZWRT-FTTR-Mesh") == 0);
	assert(strcmp(rx_intent.passphrase, "SuperSecret2026!") == 0);
	assert(rx_intent.akm_mask == ZMESH_AKM_PSK2_SAE);
	printf("[PASS] T1: IEEE 1905.1 standard TLV IDs (0x0D..0x11) + WSC M1(0x85+0x103C)->M2 verified\n");
}

static void test_t2_zwrt_backend_probe_apply_rollback(const char *root)
{
	static struct zmesh_agent_ctx ag;
	char p[256], log_buf[160];
	struct zmesh_intent_ir intent;

	(void)snprintf(p, sizeof(p), "%s/etc/config", root); mkdir_p(p);
	(void)snprintf(p, sizeof(p), "%s/tmp/sysinfo", root); mkdir_p(p);
	(void)snprintf(p, sizeof(p), "%s/sys/class/ieee80211/phy0", root); mkdir_p(p);
	(void)snprintf(p, sizeof(p), "%s/sys/class/ieee80211/phy1", root); mkdir_p(p);
	(void)snprintf(p, sizeof(p), "%s/work", root); mkdir_p(p);

	(void)snprintf(p, sizeof(p), "%s/tmp/sysinfo/model", root);
	write_text(p, "ZTE G7615AV5\n");
	(void)snprintf(p, sizeof(p), "%s/sys/class/ieee80211/phy0/macaddress", root);
	write_text(p, "3a:f6:cf:8d:19:14\n");
	(void)snprintf(p, sizeof(p), "%s/sys/class/ieee80211/phy1/macaddress", root);
	write_text(p, "3a:f6:cf:8d:19:15\n");
	(void)snprintf(p, sizeof(p), "%s/etc/config/wireless", root);
	write_text(p,
		"config wifi-device 'radio0'\n"
		"\toption band '2g'\n"
		"\toption channel '1'\n"
		"\toption htmode 'HE40'\n"
		"\n"
		"config wifi-iface 'default_radio0'\n"
		"\toption device 'radio0'\n"
		"\toption network 'lan'\n"
		"\toption mode 'ap'\n"
		"\toption ssid 'ZWRT-2G'\n"
		"\toption encryption 'none'\n"
		"\n"
		"config wifi-device 'radio1'\n"
		"\toption band '5g'\n"
		"\toption channel '36'\n"
		"\toption htmode 'HE160'\n"
		"\n"
		"config wifi-iface 'default_radio1'\n"
		"\toption device 'radio1'\n"
		"\toption network 'lan'\n"
		"\toption mode 'ap'\n"
		"\toption ssid 'ZWRT-5G'\n"
		"\toption encryption 'none'\n");

	(void)snprintf(p, sizeof(p), "%s/work", root);
	zmesh_zwrt_set_root_prefix(root);
	zmesh_zwrt_set_work_dir(p);
	zmesh_zwrt_set_options(false, 60U, "br-lan");

	zmesh_agent_init(&ag, "br-lan", p);
	zmesh_agent_register_builtins(&ag);
	assert(zmesh_agent_select_backend(&ag, "zwrt") == ZMESH_OK);
	assert(zmesh_agent_refresh_telemetry(&ag) == ZMESH_OK);
	assert(ag.radio_count == 2U);
	assert(ag.radios[0].band == 0U && ag.radios[0].bw_mhz == 40U);
	assert(ag.radios[1].band == 1U && ag.radios[1].bw_mhz == 160U);
	assert(strcmp(ag.model, "ZTE G7615AV5") == 0);

	memset(&intent, 0, sizeof(intent));
	intent.tx_id = 42U;
	(void)snprintf(intent.ssid, sizeof(intent.ssid), "MyHome-FTTR");
	(void)snprintf(intent.passphrase, sizeof(intent.passphrase), "Pass12345678");
	intent.akm_mask = ZMESH_AKM_PSK2_SAE;
	intent.roam_11k = true;
	intent.roam_11v = true;
	intent.roam_11r = true;

	assert(zmesh_agent_apply_intent(&ag, &intent, log_buf, sizeof(log_buf)) == ZMESH_OK);
	(void)snprintf(p, sizeof(p), "%s/etc/config/wireless", root);
	assert(file_contains(p, "option ssid 'MyHome-FTTR'"));
	assert(file_contains(p, "option encryption 'sae-mixed'"));
	assert(file_contains(p, "option key 'Pass12345678'"));

	/* Idempotency check */
	assert(zmesh_agent_apply_intent(&ag, &intent, log_buf, sizeof(log_buf)) == ZMESH_OK);
	assert(strstr(log_buf, "idempotent skip") != NULL);

	/* Explicit rollback restores ZWRT-2G / ZWRT-5G */
	assert(zmesh_agent_rollback(&ag, 42U, log_buf, sizeof(log_buf)) == ZMESH_OK);
	assert(file_contains(p, "option ssid 'ZWRT-2G'"));
	assert(file_contains(p, "option ssid 'ZWRT-5G'"));

	/* Re-apply + confirm_2pc + M5-R2 FT-SAE comma-separated r0kh/r1kh & 11r->0 cleanup */
	intent.tx_id = 43U;
	intent.mdid  = 0x5A4DU;
	assert(zmesh_agent_apply_intent(&ag, &intent, log_buf, sizeof(log_buf)) == ZMESH_OK);
	assert(zmesh_agent_confirm_2pc(&ag, 43U, log_buf, sizeof(log_buf)) == ZMESH_OK);
	assert(file_contains(p, "option ssid 'MyHome-FTTR'"));
	assert(file_contains(p, "option ieee80211r '1'"));
	assert(file_contains(p, "option ft_over_ds '0'"));
	assert(file_contains(p, "option ft_psk_generate_local '0'"));
	{
		char kh[33], r0_line[80];
		assert(zmesh_derive_ft_kh_key("Pass12345678", 0x5A4DU, "MyHome-FTTR", kh));
		(void)snprintf(r0_line, sizeof(r0_line), "list r0kh 'ff:ff:ff:ff:ff:ff,*,%s'", kh);
		assert(file_contains(p, r0_line));
	}
	/* Toggle roam_11r -> false: verify ieee80211r='0' and r0kh/r1kh deleted (FG-ZRM-32)! */
	intent.tx_id = 44U;
	intent.roam_11r = false;
	assert(zmesh_agent_apply_intent(&ag, &intent, log_buf, sizeof(log_buf)) == ZMESH_OK);
	assert(zmesh_agent_confirm_2pc(&ag, 44U, log_buf, sizeof(log_buf)) == ZMESH_OK);
	assert(file_contains(p, "option ieee80211r '0'"));
	assert(!file_contains(p, "list r0kh"));
	assert(!file_contains(p, "list r1kh"));

	/* Counter-proof Bug #12 (ASAN UAF guard): detect_backhaul via brforward -> brif/pon/port_no */
	{
		uint8_t ctrl[6] = { 0xF6, 0x1A, 0xF7, 0xD3, 0x93, 0xB7 };
		struct {
			uint8_t  mac_addr[6];
			uint8_t  port_no;
			uint8_t  is_local;
			uint32_t ageing_timer_value;
			uint8_t  port_hi;
			uint8_t  pad0;
			uint16_t unused;
		} fdb_ent;
		char up_if[16] = "";
		FILE *ff;
		const struct zmesh_agent_backend_ops *ops = zmesh_agent_backend_zwrt_ops();

		(void)snprintf(p, sizeof(p), "%s/sys/class/net/br-lan/brif/pon", root);
		mkdir_p(p);
		(void)snprintf(p, sizeof(p), "%s/sys/class/net/br-lan/brif/pon/port_no", root);
		write_text(p, "0x8\n");
		memset(&fdb_ent, 0, sizeof(fdb_ent));
		memcpy(fdb_ent.mac_addr, ctrl, 6U);
		fdb_ent.port_no = 8U;
		(void)snprintf(p, sizeof(p), "%s/sys/class/net/br-lan/brforward", root);
		ff = fopen(p, "wb");
		assert(ff != NULL);
		assert(fwrite(&fdb_ent, sizeof(fdb_ent), 1U, ff) == 1U);
		assert(fclose(ff) == 0);
		assert(ops->detect_backhaul(ctrl, up_if, sizeof(up_if)) == ZMESH_LINK_WIRED);
		assert(strcmp(up_if, "pon") == 0);
		(void)unlink(p);
		(void)snprintf(p, sizeof(p), "%s/sys/class/net/br-lan/brif/pon/port_no", root);
		(void)unlink(p);
		(void)snprintf(p, sizeof(p), "%s/sys/class/net/br-lan/brif/pon", root);
		(void)rmdir(p);
	}
	printf("[PASS] T2: ZWRT OpenWrt 25.12 backend probe/apply/idempotent/rollback/2PC/brforward verified\n");
}

static size_t count_pending(const char *work)
{
	char cmd[256], out[32] = "";
	FILE *fp;

	(void)snprintf(cmd, sizeof(cmd), "ls %s 2>/dev/null | grep -c '^zwrt-tx-pending\\.'", work);
	fp = popen(cmd, "r");
	assert(fp != NULL);
	if (!fgets(out, sizeof(out), fp))
		out[0] = '\0';
	(void)pclose(fp);
	return (size_t)strtoul(out, NULL, 10);
}

/* WSC TLV of a single-TLV M2 CMDU */
static const struct zmesh_tlv_span *m2_wsc(const uint8_t *cmdu, size_t len,
					   struct zmesh_tlv_index *tlvs)
{
	struct zmesh_cmdu_hdr hdr;

	assert(zmesh_cmdu_parse(cmdu, len, &hdr, tlvs) == ZMESH_OK);
	return zmesh_tlv_find(tlvs, ZMESH_TLV_WSC);
}

/*
 * R1: dual-band agent, one M1 (RF Bands 0x03) -> M2 with one WSC TLV per
 * band from a controller with dual-band unification off. Both bands must
 * keep their own SSID/key through one commit and one 2PC transaction.
 */
static void test_t2b_per_band_m2(const char *root)
{
	static struct zmesh_agent_ctx ag;
	static struct zmesh_wsc_session reg;
	static uint8_t tx[1536], reply[1536], m2a[1536], m2b[1536], both[1536];
	struct zmesh_intent_ir i2, i5;
	struct zmesh_cmdu_hdr hdr;
	struct zmesh_tlv_index tlvs, ta, tb;
	const struct zmesh_tlv_span *wsc, *wa, *wb;
	struct zmesh_cmdu_writer w;
	struct zmesh_ext_caps_msg caps;
	const uint8_t *cp;
	uint8_t ctrl[6] = { 0x02, 0x5A, 0x4D, 0x00, 0x00, 0x01 };
	char p[256], work[256], log_buf[160], *wl;
	size_t tx_len = 0U, rep_len = 0U, la = 0U, lb = 0U, lboth = 0U, cplen = 0U;
	FILE *fp;
	long sz;

	(void)snprintf(p, sizeof(p), "%s/etc/config/wireless", root);
	write_text(p,
		"config wifi-device 'radio0'\n"
		"\toption band '2g'\n"
		"\toption channel '1'\n"
		"\toption htmode 'HE40'\n"
		"\n"
		"config wifi-iface 'default_radio0'\n"
		"\toption device 'radio0'\n"
		"\toption network 'lan'\n"
		"\toption mode 'ap'\n"
		"\toption ssid 'ZWRT-2G'\n"
		"\toption encryption 'none'\n"
		"\n"
		"config wifi-device 'radio1'\n"
		"\toption band '5g'\n"
		"\toption channel '36'\n"
		"\toption htmode 'HE160'\n"
		"\n"
		"config wifi-iface 'default_radio1'\n"
		"\toption device 'radio1'\n"
		"\toption network 'lan'\n"
		"\toption mode 'ap'\n"
		"\toption ssid 'ZWRT-5G'\n"
		"\toption encryption 'none'\n");
	(void)snprintf(work, sizeof(work), "%s/work-perband", root);
	mkdir_p(work);
	zmesh_zwrt_set_root_prefix(root);
	zmesh_zwrt_set_work_dir(work);
	zmesh_zwrt_set_options(false, 60U, "br-lan");
	zmesh_agent_init(&ag, "br-lan", work);
	zmesh_agent_register_builtins(&ag);
	assert(zmesh_agent_select_backend(&ag, "zwrt") == ZMESH_OK);
	assert(zmesh_agent_refresh_telemetry(&ag) == ZMESH_OK);

	/* Controller answers the search; the agent's M1 says it takes per-band M2 */
	assert(zmesh_1905_build_autocfg_resp(tx, sizeof(tx), &tx_len, 10U,
					     ZMESH_1905_BAND_5G, NULL) == ZMESH_OK);
	assert(zmesh_agent_handle_cmdu(&ag, ctrl, tx, tx_len, reply, sizeof(reply),
				       &rep_len) == ZMESH_OK);
	assert(zmesh_cmdu_parse(reply, rep_len, &hdr, &tlvs) == ZMESH_OK);
	assert(hdr.msg_type == ZMESH_CMDU_AP_AUTOCFG_WSC);
	cp = zmesh_ext_find_sub(&tlvs, ZMESH_EXT_SUB_CAPS, NULL, &cplen);
	assert(cp && zmesh_ext_parse_caps(cp, cplen, &caps) == ZMESH_OK);
	assert((caps.caps_bitmap & ZMESH_EXT_CAP_WSC_PER_BAND) != 0U);
	wsc = zmesh_tlv_find(&tlvs, ZMESH_TLV_WSC);
	assert(wsc && zmesh_wsc_parse_m1_tlv(wsc->val, wsc->len, &reg) == ZMESH_OK);

	memset(&i2, 0, sizeof(i2));
	(void)snprintf(i2.ssid, sizeof(i2.ssid), "Home-2G");
	(void)snprintf(i2.passphrase, sizeof(i2.passphrase), "pass-2g-1234");
	i2.akm_mask = ZMESH_AKM_PSK2_SAE;
	i2.band_mask = 0x01U;
	memset(&i5, 0, sizeof(i5));
	(void)snprintf(i5.ssid, sizeof(i5.ssid), "Home-5G");
	(void)snprintf(i5.passphrase, sizeof(i5.passphrase), "pass-5g-5678");
	i5.akm_mask = ZMESH_AKM_SAE;
	i5.band_mask = 0x02U;
	assert(zmesh_wsc_build_m2_cmdu(&reg, ctrl, &i2, 11U, NULL, m2a, sizeof(m2a), &la) == ZMESH_OK);
	assert(zmesh_wsc_build_m2_cmdu(&reg, ctrl, &i5, 11U, NULL, m2b, sizeof(m2b), &lb) == ZMESH_OK);
	wa = m2_wsc(m2a, la, &ta);
	wb = m2_wsc(m2b, lb, &tb);
	assert(wa && wb);
	zmesh_cmdu_init(&w, both, sizeof(both), ZMESH_CMDU_AP_AUTOCFG_WSC, 11U,
			ZMESH_1905_FLAG_LAST_FRAG);
	assert(zmesh_cmdu_put_tlv(&w, ZMESH_TLV_AP_RADIO_ID, ctrl, 6U) == ZMESH_OK);
	assert(zmesh_cmdu_put_tlv(&w, ZMESH_TLV_WSC, wa->val, wa->len) == ZMESH_OK);
	assert(zmesh_cmdu_put_tlv(&w, ZMESH_TLV_WSC, wb->val, wb->len) == ZMESH_OK);
	assert(zmesh_cmdu_finish(&w, &lboth) == ZMESH_OK);
	assert(lboth <= 1500U);

	assert(zmesh_agent_handle_cmdu(&ag, ctrl, both, lboth, reply, sizeof(reply),
				       &rep_len) == ZMESH_OK);
	assert(ag.wsc_completed == 1U);
	assert(ag.current_intent.per_band_mask == 0x02U);
	assert(strcmp(ag.current_intent.ssid, "Home-2G") == 0);
	assert(strcmp(ag.current_intent.per_band[1].ssid, "Home-5G") == 0);

	/* radio0 keeps the 2.4G values, radio1 the 5G ones */
	fp = fopen(p, "rb");
	assert(fp != NULL);
	assert(fseek(fp, 0, SEEK_END) == 0);
	sz = ftell(fp);
	rewind(fp);
	wl = calloc(1U, (size_t)sz + 1U);
	assert(wl && fread(wl, 1U, (size_t)sz, fp) == (size_t)sz);
	fclose(fp);
	{
		char *r1 = strstr(wl, "config wifi-iface 'default_radio1'");
		assert(r1 != NULL);
		*r1 = '\0';
		assert(strstr(wl, "option ssid 'Home-2G'") && strstr(wl, "option key 'pass-2g-1234'"));
		assert(strstr(wl, "option encryption 'sae-mixed'") && !strstr(wl, "Home-5G"));
		*r1 = 'c';
		assert(strstr(r1, "option ssid 'Home-5G'") && strstr(r1, "option key 'pass-5g-5678'"));
		assert(strstr(r1, "option encryption 'sae'") && !strstr(r1, "Home-2G"));
	}
	free(wl);
	assert(!file_contains(p, "ZWRT-2G") && !file_contains(p, "ZWRT-5G"));

	/*
	 * One transaction (wsc_completed == 1 above), confirmed at once: an M2
	 * has no 2PC commit from the controller, so no pending marker is left
	 * for the deadman. A second confirm is harmless.
	 */
	assert(!ag.pending_2pc_armed);
	assert(count_pending(work) == 0U);
	assert(zmesh_agent_confirm_2pc(&ag, ag.pending_tx_id, log_buf, sizeof(log_buf)) == ZMESH_OK);
	assert(count_pending(work) == 0U);
	assert(file_contains(p, "option ssid 'Home-5G'") && file_contains(p, "option ssid 'Home-2G'"));

	/* Same M2 content again: idempotent, no new transaction */
	assert(zmesh_agent_apply_intent(&ag, &ag.current_intent, log_buf, sizeof(log_buf)) == ZMESH_OK);
	assert(strstr(log_buf, "idempotent skip") != NULL);
	assert(count_pending(work) == 0U);

	/* A legacy single-TLV M2 (RF Bands 0x03) still sets every band */
	assert(zmesh_1905_build_autocfg_resp(tx, sizeof(tx), &tx_len, 12U,
					     ZMESH_1905_BAND_5G, NULL) == ZMESH_OK);
	ag.wsc_inflight_until_ms = 0ULL;
	assert(zmesh_agent_handle_cmdu(&ag, ctrl, tx, tx_len, reply, sizeof(reply),
				       &rep_len) == ZMESH_OK);
	wsc = m2_wsc(reply, rep_len, &tlvs);
	assert(wsc && zmesh_wsc_parse_m1_tlv(wsc->val, wsc->len, &reg) == ZMESH_OK);
	i2.band_mask = 0x03U;
	assert(zmesh_wsc_build_m2_cmdu(&reg, ctrl, &i2, 13U, NULL, m2a, sizeof(m2a), &la) == ZMESH_OK);
	assert(zmesh_agent_handle_cmdu(&ag, ctrl, m2a, la, reply, sizeof(reply),
				       &rep_len) == ZMESH_OK);
	assert(ag.current_intent.per_band_mask == 0U);
	assert(!file_contains(p, "Home-5G"));
	assert(zmesh_agent_confirm_2pc(&ag, ag.pending_tx_id, log_buf, sizeof(log_buf)) == ZMESH_OK);

	/* ZMesh-Ext intent: per-band tail parsed, older body still accepted */
	{
		static const uint8_t body[] = {
			0, 0, 0, 9, 0x03, 6, 36, 0x06,
			7, 'H', 'o', 'm', 'e', '-', '2', 'G',
			12, 'p', 'a', 's', 's', '-', '2', 'g', '-', '1', '2', '3', '4',
			1,
			0x02, 0x02, 7, 'H', 'o', 'm', 'e', '-', '5', 'G',
			12, 'p', 'a', 's', 's', '-', '5', 'g', '-', '5', '6', '7', '8'
		};
		struct zmesh_intent_ir ei;

		assert(zmesh_ext_parse_intent(body, sizeof(body), &ei) == ZMESH_OK);
		assert(strcmp(ei.ssid, "Home-2G") == 0 && ei.per_band_mask == 0x02U);
		assert(strcmp(ei.per_band[1].ssid, "Home-5G") == 0);
		assert(strcmp(ei.per_band[1].passphrase, "pass-5g-5678") == 0);
		assert(ei.per_band[1].akm_mask == ZMESH_AKM_SAE);
		assert(zmesh_ext_parse_intent(body, 29U, &ei) == ZMESH_OK);
		assert(ei.per_band_mask == 0U);
		/* Truncated tail: 2.4G values kept, no per-band entry */
		assert(zmesh_ext_parse_intent(body, sizeof(body) - 3U, &ei) == ZMESH_OK);
		assert(strcmp(ei.ssid, "Home-2G") == 0 && ei.per_band_mask == 0U);
	}

	/*
	 * Rejoin after an FTTR unbind: wifi-default-names left the default
	 * names with the controller's keys. The per-band M2 must still apply
	 * (names differ, no idempotent skip) and bring both names back.
	 */
	write_text(p,
		"config wifi-device 'radio0'\n\toption band '2g'\n\toption channel '1'\n\n"
		"config wifi-iface 'default_radio0'\n\toption device 'radio0'\n"
		"\toption network 'lan'\n\toption mode 'ap'\n\toption ssid 'ZWRT-2G'\n"
		"\toption encryption 'sae-mixed'\n\toption key 'pass-2g-1234'\n\n"
		"config wifi-device 'radio1'\n\toption band '5g'\n\toption channel '36'\n\n"
		"config wifi-iface 'default_radio1'\n\toption device 'radio1'\n"
		"\toption network 'lan'\n\toption mode 'ap'\n\toption ssid 'ZWRT-5G'\n"
		"\toption encryption 'sae'\n\toption key 'pass-5g-5678'\n");
	assert(zmesh_agent_refresh_telemetry(&ag) == ZMESH_OK);
	assert(zmesh_1905_build_autocfg_resp(tx, sizeof(tx), &tx_len, 14U,
					     ZMESH_1905_BAND_5G, NULL) == ZMESH_OK);
	ag.wsc_inflight_until_ms = 0ULL;
	assert(zmesh_agent_handle_cmdu(&ag, ctrl, tx, tx_len, reply, sizeof(reply),
				       &rep_len) == ZMESH_OK);
	wsc = m2_wsc(reply, rep_len, &tlvs);
	assert(wsc && zmesh_wsc_parse_m1_tlv(wsc->val, wsc->len, &reg) == ZMESH_OK);
	i2.band_mask = 0x01U;
	assert(zmesh_wsc_build_m2_cmdu(&reg, ctrl, &i2, 15U, NULL, m2a, sizeof(m2a), &la) == ZMESH_OK);
	assert(zmesh_wsc_build_m2_cmdu(&reg, ctrl, &i5, 15U, NULL, m2b, sizeof(m2b), &lb) == ZMESH_OK);
	wa = m2_wsc(m2a, la, &ta);
	wb = m2_wsc(m2b, lb, &tb);
	assert(wa && wb);
	zmesh_cmdu_init(&w, both, sizeof(both), ZMESH_CMDU_AP_AUTOCFG_WSC, 15U,
			ZMESH_1905_FLAG_LAST_FRAG);
	assert(zmesh_cmdu_put_tlv(&w, ZMESH_TLV_AP_RADIO_ID, ctrl, 6U) == ZMESH_OK);
	assert(zmesh_cmdu_put_tlv(&w, ZMESH_TLV_WSC, wa->val, wa->len) == ZMESH_OK);
	assert(zmesh_cmdu_put_tlv(&w, ZMESH_TLV_WSC, wb->val, wb->len) == ZMESH_OK);
	assert(zmesh_cmdu_finish(&w, &lboth) == ZMESH_OK);
	assert(zmesh_agent_handle_cmdu(&ag, ctrl, both, lboth, reply, sizeof(reply),
				       &rep_len) == ZMESH_OK);
	assert(ag.current_intent.per_band_mask == 0x02U);
	(void)zmesh_agent_confirm_2pc(&ag, ag.pending_tx_id, log_buf, sizeof(log_buf));
	assert(file_contains(p, "option ssid 'Home-2G'") && file_contains(p, "option ssid 'Home-5G'"));
	assert(!file_contains(p, "ZWRT-2G") && !file_contains(p, "ZWRT-5G"));
	assert(file_contains(p, "option key 'pass-2g-1234'") && file_contains(p, "option key 'pass-5g-5678'"));
	assert(!file_contains(p, "option encryption 'none'"));

	zmesh_wsc_session_clear(&reg);
	(void)snprintf(p, sizeof(p), "%s/work", root);
	zmesh_zwrt_set_work_dir(p);
	printf("[PASS] T2b: per-band WSC M2 (2.4G/5G names kept apart, one 2PC tx), legacy M2, ext tail, rejoin from default names\n");
}

static void test_t3_l1_isp_pon_rejection_and_l2_guards(const char *root)
{
	static struct zmesh_fttr_adopt_ctx fc;
	struct zmesh_fttr_l1_info l1;
	char p[256], sock[128], reason[96];
	pid_t pid;

	(void)snprintf(p, sizeof(p), "%s/sys/class/net/pon", root); mkdir_p(p);
	(void)snprintf(p, sizeof(p), "%s/sys/class/net/pon/carrier", root);
	write_text(p, "1\n");
	(void)snprintf(p, sizeof(p), "%s/etc/config/zte_mesh", root);
	write_text(p, "config mesh 'global'\n\toption enabled '0'\n\toption role 'auto'\n");
	(void)snprintf(sock, sizeof(sock), "%s/pond.sock", root);

	zmesh_fttr_adopt_init(&fc, "br-lan", true, false, false);
	zmesh_fttr_adopt_set_paths(&fc, root, sock);

	/* Case A: Normal ISP ZTE OLT (NOT ZWRT-FTTR) MUST be rejected! */
	pid = start_mock_pond(sock,
			      "{\"olt_vendor_id\":\"ZTEG\",\"olt_equipment_id\":\"C600-OLT\"}\n",
			      "{\"service_ready\":true,\"count\":2}\n");
	assert(!zmesh_fttr_check_l1(&fc, &l1));
	assert(l1.pond_reachable && !l1.is_zwrt_fttr && l1.service_ready);
	stop_mock_pond(pid, sock);

	/* Case B: ZWRT-FTTR OLT still in O3 (service_ready=false) MUST be rejected! */
	pid = start_mock_pond(sock,
			      "{\"olt_vendor_id\":\"ZTEG\",\"olt_equipment_id\":\"ZWRT-FTTR\"}\n",
			      "{\"service_ready\":false,\"count\":0}\n");
	assert(!zmesh_fttr_check_l1(&fc, &l1));
	assert(l1.is_zwrt_fttr && !l1.service_ready);
	stop_mock_pond(pid, sock);

	/* Case C: ZWRT-FTTR O5 + service_ready=true + pon/carrier=1 -> L1 PASS */
	pid = start_mock_pond(sock,
			      "{\"olt_vendor_id\":\"ZTEG\",\"olt_equipment_id\":\"ZWRT-FTTR\"}\n",
			      "{\"service_ready\":true,\"count\":2}\n");
	assert(zmesh_fttr_check_l1(&fc, &l1));
	assert(l1.is_zwrt_fttr && l1.service_ready && l1.pon_carrier);
	stop_mock_pond(pid, sock);

	/* L0/L2 Guard A: Local Controller yields */
	(void)snprintf(p, sizeof(p), "%s/etc/config/zte_mesh", root);
	write_text(p, "config mesh 'global'\n\toption enabled '1'\n\toption role 'controller'\n");
	assert(zmesh_fttr_should_yield(&fc, reason, sizeof(reason)));
	assert(!zmesh_fttr_check_l2(&fc, reason, sizeof(reason)));

	/* L0/L2 Guard B: Active FTTR Master (zte-fttrd online_count=1) yields */
	write_text(p, "config mesh 'global'\n\toption enabled '0'\n\toption role 'auto'\n");
	(void)snprintf(p, sizeof(p), "%s/tmp/zte-fttr-status.json", root);
	write_text(p, "{\"hw_ready\":true,\"laser_on\":true,\"online_count\":1}\n");
	assert(zmesh_fttr_should_yield(&fc, reason, sizeof(reason)));
	(void)unlink(p);

	/* L2 Guard C: Active ISP PPPoE WAN blocks adoption */
	(void)snprintf(p, sizeof(p), "%s/sys/class/net/pppoe-wan", root); mkdir_p(p);
	(void)snprintf(p, sizeof(p), "%s/sys/class/net/pppoe-wan/carrier", root);
	write_text(p, "1\n");
	assert(!zmesh_fttr_check_l2(&fc, reason, sizeof(reason)));
	write_text(p, "0\n");
	assert(zmesh_fttr_check_l2(&fc, reason, sizeof(reason)));

	printf("[PASS] T3: L1 ISP-PON rejection & L0/L2 Controller/Master/PPPoE guards verified\n");
}

static void test_t4_l3_scheme_a_handshake_adopt_confirm_and_rollback(const char *root)
{
	static struct zmesh_agent_ctx ag;
	static struct zmesh_fttr_adopt_ctx fc;
	char p[256], sock[128];
	int sv[2];
	pid_t pid;
	bool reopen = false;
	uint8_t local_mac[6] = { 0x3A, 0xF6, 0xCF, 0x8D, 0x19, 0x13 };
	uint8_t peer_sub[6]  = { 0xAA, 0xBB, 0xCC, 0x11, 0x22, 0x33 };
	uint8_t master_mac[6] = { 0x3A, 0xF6, 0xCF, 0x8D, 0x20, 0x01 };
	uint8_t frame[256], cmdu[128];
	size_t clen = 0U;

	(void)snprintf(p, sizeof(p), "%s/sys/class/net/br-lan/brif", root); mkdir_p(p);
	(void)snprintf(p, sizeof(p), "%s/etc/config/network", root);
	write_text(p, "config interface 'lan'\n\toption proto 'static'\n\toption ipaddr '192.168.1.1'\n");
	(void)snprintf(p, sizeof(p), "%s/etc/config/dhcp", root);
	write_text(p, "config dhcp 'lan'\n\toption dhcpv4 'server'\n");
	(void)snprintf(p, sizeof(p), "%s/etc/config/firewall", root);
	write_text(p, "config defaults\n");
	(void)snprintf(sock, sizeof(sock), "%s/pond_l3.sock", root);

	pid = start_mock_pond(sock,
			      "{\"olt_vendor_id\":\"ZTEG\",\"olt_equipment_id\":\"ZWRT-FTTR\"}\n",
			      "{\"service_ready\":true,\"count\":2}\n");

	zmesh_agent_init(&ag, "br-lan", root);
	memcpy(ag.al_mac, local_mac, 6U);

	zmesh_fttr_adopt_init(&fc, "br-lan", true, false, false);
	zmesh_fttr_adopt_set_paths(&fc, root, sock);
	fc.deadman_sec = 2U; /* Fast dead-man test for rollback path */

	assert(socketpair(AF_UNIX, SOCK_DGRAM, 0, sv) == 0);
	zmesh_fttr_adopt_attach_probe_fd(&fc, sv[0], local_mac);

	/* First tick enters L3 probing & emits 1905.1 discovery/search over `pon` */
	zmesh_fttr_adopt_tick(&fc, &ag, 10000ULL, &reopen);
	assert(fc.state == ZMESH_FTTR_ST_PROBING_L3);
	assert(!reopen);
	assert(fc.probe_tx_cnt >= 2U);

	/* Inject a peer Sub ONT 0x0000 Discovery -> MUST NOT trigger adoption! */
	assert(zmesh_1905_build_discovery(cmdu, sizeof(cmdu), &clen, 1U,
					  peer_sub, peer_sub, NULL) == ZMESH_OK);
	memcpy(frame, ZMESH_1905_MCAST_MAC, 6U);
	memcpy(frame + 6, peer_sub, 6U);
	frame[12] = 0x89U; frame[13] = 0x3AU;
	memcpy(frame + 14, cmdu, clen);
	assert(send(sv[1], frame, 14U + clen, 0) > 0);
	assert(!zmesh_fttr_handle_probe_rx(&fc, &ag));
	assert(fc.probe_rx_ctrl_cnt == 0U);

	/* Inject Master Controller 0x0008 AP-Autoconfig Response -> confirms L3! */
	assert(zmesh_1905_build_autocfg_resp(cmdu, sizeof(cmdu), &clen, 2U,
					     ZMESH_1905_BAND_5G, NULL) == ZMESH_OK);
	memcpy(frame, local_mac, 6U);
	memcpy(frame + 6, master_mac, 6U);
	frame[12] = 0x89U; frame[13] = 0x3AU;
	memcpy(frame + 14, cmdu, clen);
	assert(send(sv[1], frame, 14U + clen, 0) > 0);
	assert(zmesh_fttr_handle_probe_rx(&fc, &ag));
	assert(fc.probe_rx_ctrl_cnt == 1U);
	assert(memcmp(fc.ctrl_mac, master_mac, 6U) == 0);

	/* Next tick executes atomic adoption, sets need_reopen_l2, arms 2PC */
	zmesh_fttr_adopt_tick(&fc, &ag, 14000ULL, &reopen);
	assert(reopen == true);
	assert(fc.state == ZMESH_FTTR_ST_ADOPTING_2PC);
	assert(zmesh_fttr_is_pon_bridged(&fc));
	(void)snprintf(p, sizeof(p), "%s/etc/zte-mesh-net-pending", root);
	assert(access(p, F_OK) == 0);

	/* A pin left from before an unbind does not confirm, also with DHCPv4 */
	ag.controller_pinned = true;
	zmesh_agent_release_controller(&ag);
	(void)snprintf(p, sizeof(p), "%s/tmp/zmesh-test-dhcp-ok", root);
	write_text(p, "192.168.2.150\n");
	zmesh_fttr_adopt_tick(&fc, &ag, 14500ULL, &reopen);
	assert(fc.state == ZMESH_FTTR_ST_ADOPTING_2PC);

	/* Confirm 2PC once DHCPv4 + Controller pinned -> removes pending sentinel! */
	ag.controller_pin_stale = false;
	zmesh_fttr_adopt_tick(&fc, &ag, 15000ULL, &reopen);
	assert(fc.state == ZMESH_FTTR_ST_ADOPTED);
	(void)snprintf(p, sizeof(p), "%s/etc/zte-mesh-net-pending", root);
	assert(access(p, F_OK) != 0);
	assert(fc.probe_rx_ctrl_cnt == 0U);

	/* pon leaves br-lan later (unbind / manual): no re-adopt on the old confirm */
	close(sv[1]);
	(void)snprintf(p, sizeof(p), "%s/sys/class/net/br-lan/brif/pon", root);
	(void)rmdir(p);
	assert(socketpair(AF_UNIX, SOCK_DGRAM, 0, sv) == 0);
	zmesh_fttr_adopt_attach_probe_fd(&fc, sv[0], local_mac);
	zmesh_fttr_adopt_tick(&fc, &ag, 19000ULL, &reopen);
	assert(fc.state == ZMESH_FTTR_ST_PROBING_L3);
	assert(fc.probe_rx_ctrl_cnt == 0U);

	close(sv[1]);
	zmesh_fttr_adopt_close(&fc);
	stop_mock_pond(pid, sock);

	/* Rollback counter-proof: unconfirmed adoption auto-restores network config */
	(void)snprintf(p, sizeof(p), "%s/sys/class/net/br-lan/brif/pon", root);
	(void)rmdir(p);
	(void)snprintf(p, sizeof(p), "%s/tmp/zmesh-test-dhcp-ok", root);
	(void)unlink(p);
	(void)snprintf(p, sizeof(p), "%s/etc/config/network", root);
	write_text(p, "config interface 'lan'\n\toption proto 'static'\n\toption ipaddr '192.168.1.1'\n");

	(void)snprintf(p, sizeof(p), "%s/etc/config/pon", root);
	write_text(p, "config pon 'main'\n\toption fttr_slave '0'\n");

	pid = start_mock_pond(sock,
			      "{\"olt_vendor_id\":\"ZTEG\",\"olt_equipment_id\":\"ZWRT-FTTR\"}\n",
			      "{\"service_ready\":true,\"count\":2}\n");
	zmesh_fttr_adopt_init(&fc, "br-lan", true, false, false);
	zmesh_fttr_adopt_set_paths(&fc, root, sock);
	fc.deadman_sec = 1U;
	assert(socketpair(AF_UNIX, SOCK_DGRAM, 0, sv) == 0);
	zmesh_fttr_adopt_attach_probe_fd(&fc, sv[0], local_mac);
	ag.controller_pinned = false;
	zmesh_fttr_adopt_tick(&fc, &ag, 20000ULL, &reopen);
	assert(send(sv[1], frame, 14U + clen, 0) > 0);
	assert(zmesh_fttr_handle_probe_rx(&fc, &ag));
	zmesh_fttr_adopt_tick(&fc, &ag, 24000ULL, &reopen);
	assert(fc.state == ZMESH_FTTR_ST_ADOPTING_2PC);
	/* Simulate modified network config while unconfirmed */
	(void)snprintf(p, sizeof(p), "%s/etc/config/network", root);
	write_text(p, "config interface 'lan'\n\toption proto 'dhcp'\n\toption fttr_slave '1'\n");
	(void)snprintf(p, sizeof(p), "%s/etc/config/pon", root);
	write_text(p, "config pon 'main'\n\toption fttr_slave '1'\n");
	/* Wait 2s for 1s detached setsid dead-man watchdog to auto-rollback */
	(void)sleep(2U);
	assert(file_contains(p, "option fttr_slave '0'"));
	(void)unlink(p);
	(void)snprintf(p, sizeof(p), "%s/etc/config/network", root);
	assert(file_contains(p, "option ipaddr '192.168.1.1'"));
	(void)snprintf(p, sizeof(p), "%s/etc/zte-mesh-net-pending", root);
	assert(access(p, F_OK) != 0);

	close(sv[1]);
	zmesh_fttr_adopt_close(&fc);
	stop_mock_pond(pid, sock);
	printf("[PASS] T4: L3 Scheme A handshake, peer-ONT reject, atomic adopt, 2PC confirm & dead-man rollback verified\n");
}

static void read_flag(const char *path, char *out, size_t cap)
{
	FILE *fp = fopen(path, "rb");
	size_t n = 0U;

	out[0] = '\0';
	if (!fp)
		return;
	n = fread(out, 1U, cap - 1U, fp);
	fclose(fp);
	out[n] = '\0';
}

/* (A) OLT authentication gate + sanitising of OLT-provided strings */
static void test_t5_l1_auth_gate_and_sanitize(const char *root)
{
	static struct zmesh_fttr_adopt_ctx fc;
	static const struct {
		const char *status;
		bool        l1_pass;
		int         auth;
	} cases[] = {
		{ "{\"authentication_status\":1,\"olt_equipment_id\":\"ZWRT-FTTR\"}\n",    true,  1 },
		{ "{\"authentication_status\":null,\"olt_equipment_id\":\"ZWRT-FTTR\"}\n", true, -1 },
		{ "{\"olt_equipment_id\":\"ZWRT-FTTR\"}\n",                                  true, -1 },
		{ "{\"authentication_status\":0,\"olt_equipment_id\":\"ZWRT-FTTR\"}\n",    false, 0 },
		{ "{\"authentication_status\":2,\"olt_equipment_id\":\"ZWRT-FTTR\"}\n",    false, 2 },
		{ "{\"authentication_status\":3,\"olt_equipment_id\":\"ZWRT-FTTR\"}\n",    false, 3 },
	};
	struct zmesh_fttr_l1_info l1;
	char sock[128];
	size_t i;
	pid_t pid;

	(void)snprintf(sock, sizeof(sock), "%s/pond_auth.sock", root);
	zmesh_fttr_adopt_init(&fc, "br-lan", true, false, false);
	zmesh_fttr_adopt_set_paths(&fc, root, sock);

	for (i = 0U; i < sizeof(cases) / sizeof(cases[0]); ++i) {
		pid = start_mock_pond(sock, cases[i].status,
				      "{\"service_ready\":true,\"count\":2}\n");
		assert(zmesh_fttr_check_l1(&fc, &l1) == cases[i].l1_pass);
		assert(l1.is_zwrt_fttr && l1.service_ready);
		assert(l1.auth_status == cases[i].auth);
		assert(l1.auth_ok == cases[i].l1_pass);
		stop_mock_pond(pid, sock);
	}

	/* Injection attempt behind a genuine prefix: matched, but stored sanitised */
	pid = start_mock_pond(sock,
			      "{\"olt_vendor_id\":\"ZT$(reboot)EG\","
			      "\"olt_equipment_id\":\"ZWRT-FTTR';rm -rf /;'\","
			      "\"sn\":\"ABCD 1234\\\\\\\"x<y>\"}\n",
			      "{\"service_ready\":true}\n");
	assert(zmesh_fttr_check_l1(&fc, &l1));
	assert(strcmp(l1.olt_equipment_id, "ZWRT-FTTRrm-rf") == 0);
	assert(strcmp(l1.olt_vendor, "ZTrebootEG") == 0);
	assert(strcmp(l1.onu_sn, "ABCD1234xy") == 0);
	stop_mock_pond(pid, sock);

	/* Bytes stripped by the sanitiser must not turn a mismatch into a match */
	pid = start_mock_pond(sock,
			      "{\"olt_equipment_id\":\"ZW RT-FTTR\"}\n",
			      "{\"service_ready\":true}\n");
	assert(!zmesh_fttr_check_l1(&fc, &l1));
	assert(!l1.is_zwrt_fttr);
	assert(strcmp(l1.olt_equipment_id, "ZWRT-FTTR") == 0);
	stop_mock_pond(pid, sock);

	printf("[PASS] T5: L1 OLT auth gate (1/null/absent pass, 0/2/3 block) + OLT string sanitising verified\n");
}

/* (D) L2 guard reads zmesh, falls back to zte_mesh only when the option is absent */
static void test_t6_l2_guard_zmesh_first(const char *root)
{
	static struct zmesh_fttr_adopt_ctx fc;
	char zm[256], zt[256], reason[96];

	(void)snprintf(zm, sizeof(zm), "%s/etc/config/zmesh", root);
	(void)snprintf(zt, sizeof(zt), "%s/etc/config/zte_mesh", root);
	zmesh_fttr_adopt_init(&fc, "br-lan", true, false, false);
	zmesh_fttr_adopt_set_paths(&fc, root, NULL);

	write_text(zt, "config mesh 'global'\n\toption enabled '0'\n");
	write_text(zm, "config zmesh 'global'\n\toption enabled '0'\n\toption user_disabled '1'\n");
	assert(!zmesh_fttr_check_l2(&fc, reason, sizeof(reason)));
	assert(strcmp(reason, "local zmesh user_disabled=1") == 0);

	write_text(zm, "config zmesh 'global'\n\toption enabled '0'\n\toption role 'agent'\n");
	write_text(zt, "config mesh 'global'\n\toption user_disabled '1'\n");
	assert(!zmesh_fttr_check_l2(&fc, reason, sizeof(reason)));
	/* The zte_mesh fallback yields in zmesh_fttr_should_yield() (as upstream) */
	assert(strstr(reason, "user_disabled=1") != NULL);

	write_text(zm, "config zmesh 'global'\n\toption user_disabled '0'\n");
	assert(zmesh_fttr_check_l2(&fc, reason, sizeof(reason)));

	/*
	 * enabled=0: a controller switched off yields; a Lite unit waiting for
	 * a controller and an adopted FTTR slave (both role=agent) do not
	 */
	write_text(zt, "config mesh 'global'\n\toption enabled '0'\n");
	write_text(zm, "config zmesh 'global'\n\toption enabled '0'\n\toption role 'controller'\n");
	assert(zmesh_fttr_should_yield(&fc, reason, sizeof(reason)));
	assert(strcmp(reason, "local zmesh enabled=0") == 0);
	write_text(zm, "config zmesh 'global'\n\toption enabled '0'\n");
	assert(zmesh_fttr_should_yield(&fc, reason, sizeof(reason)));
	write_text(zm, "config zmesh 'global'\n\toption enabled '0'\n\toption role 'agent'\n"
		       "\toption onboard_state 'unconfigured'\n");
	assert(!zmesh_fttr_should_yield(&fc, reason, sizeof(reason)));
	assert(zmesh_fttr_check_l2(&fc, reason, sizeof(reason)));
	write_text(zm, "config zmesh 'global'\n\toption enabled '0'\n\toption role 'agent'\n"
		       "\toption fttr_slave '1'\n");
	assert(!zmesh_fttr_should_yield(&fc, reason, sizeof(reason)));
	write_text(zm, "config zmesh 'global'\n\toption enabled '0'\n\toption role 'agent'\n"
		       "\toption user_disabled '1'\n");
	assert(zmesh_fttr_should_yield(&fc, reason, sizeof(reason)));
	write_text(zt, "config mesh 'global'\n\toption user_disabled '1'\n");

	/*
	 * Switching Mesh off->on or the rejoin method (luci.zmesh) deletes
	 * user_disabled from both configs: eligible again. A pairing window
	 * and the WPS button do not.
	 * Deleting it only from zmesh would leave the zte_mesh fallback armed.
	 */
	write_text(zm, "config zmesh 'global'\n\toption enabled '1'\n");
	write_text(zt, "config mesh 'global'\n\toption user_disabled '1'\n");
	assert(!zmesh_fttr_check_l2(&fc, reason, sizeof(reason)));
	write_text(zt, "config mesh 'global'\n\toption enabled '0'\n");
	assert(zmesh_fttr_check_l2(&fc, reason, sizeof(reason)));

	write_text(zm, "config zmesh 'global'\n\toption auto_adopt_fttr '0'\n");
	write_text(zt, "config mesh 'global'\n\toption enabled '0'\n");
	assert(!zmesh_fttr_check_l2(&fc, reason, sizeof(reason)));
	assert(strcmp(reason, "auto_adopt_fttr=0") == 0);

	(void)unlink(zm);
	write_text(zt, "config mesh 'global'\n\toption enabled '0'\n\toption role 'auto'\n");
	printf("[PASS] T6: L2 guard zmesh-first with zte_mesh fallback verified\n");
}

/* (C) fttr_cascade: only the active-Master yield is lifted; STP forced on */
static void test_t7_cascade_yield_and_stp(const char *root)
{
	static struct zmesh_agent_ctx ag;
	static struct zmesh_fttr_adopt_ctx fc;
	char zm[256], st[256], stp[256], p[256], reason[96], flag[8];
	bool reopen = false;

	(void)snprintf(zm, sizeof(zm), "%s/etc/config/zmesh", root);
	(void)snprintf(st, sizeof(st), "%s/tmp/zte-fttr-status.json", root);
	(void)snprintf(p, sizeof(p), "%s/sys/class/net/br-lan/bridge", root); mkdir_p(p);
	(void)snprintf(stp, sizeof(stp), "%s/sys/class/net/br-lan/bridge/stp_state", root);
	(void)snprintf(p, sizeof(p), "%s/sys/class/net/pppoe-wan/carrier", root);
	write_text(p, "0\n");

	zmesh_fttr_adopt_init(&fc, "br-lan", true, false, false);
	zmesh_fttr_adopt_set_paths(&fc, root, NULL);
	write_text(st, "{\"hw_ready\":true,\"laser_on\":true,\"online_count\":1}\n");

	write_text(zm, "config zmesh 'global'\n\toption enabled '0'\n\toption role 'agent'\n\toption fttr_cascade '0'\n");
	assert(!zmesh_fttr_cascade_enabled(&fc));
	assert(zmesh_fttr_should_yield(&fc, reason, sizeof(reason)));
	assert(strcmp(reason, "local zte-fttrd active Master") == 0);

	write_text(zm, "config zmesh 'global'\n\toption enabled '0'\n\toption role 'agent'\n\toption fttr_cascade '1'\n");
	assert(zmesh_fttr_cascade_enabled(&fc));
	assert(!zmesh_fttr_should_yield(&fc, reason, sizeof(reason)));

	/* A local Controller still yields with cascade on */
	write_text(zm, "config zmesh 'global'\n\toption enabled '1'\n\toption role 'controller'\n"
		       "\toption passphrase 'x1234567'\n\toption fttr_cascade '1'\n");
	assert(zmesh_fttr_should_yield(&fc, reason, sizeof(reason)));
	assert(strcmp(reason, "local zmesh role=controller") == 0);

	/* A wired controller (role=master) yields, with or without a Wi-Fi profile */
	write_text(zm, "config zmesh 'global'\n\toption enabled '1'\n\toption role 'master'\n"
		       "\toption fttr_cascade '1'\n");
	assert(zmesh_fttr_should_yield(&fc, reason, sizeof(reason)));
	assert(strcmp(reason, "local zmesh role=master") == 0);
	write_text(zm, "config zmesh 'global'\n\toption enabled '0'\n\toption role 'master'\n"
		       "\toption fttr_cascade '1'\n");
	assert(zmesh_fttr_should_yield(&fc, reason, sizeof(reason)));
	assert(strcmp(reason, "local zmesh enabled=0") == 0);

	/*
	 * Bridged pon with cascade: adopted. Upstream's ensure_cascade_stp()
	 * sets network stp and stp_state by shell and does nothing under a
	 * test root prefix, so stp_state is not checked here.
	 */
	write_text(zm, "config zmesh 'global'\n\toption enabled '0'\n\toption role 'agent'\n\toption fttr_cascade '1'\n");
	write_text(stp, "0\n");
	(void)snprintf(p, sizeof(p), "%s/sys/class/net/br-lan/brif/pon", root); mkdir_p(p);
	zmesh_agent_init(&ag, "br-lan", root);
	zmesh_fttr_adopt_tick(&fc, &ag, 50000ULL, &reopen);
	assert(fc.state == ZMESH_FTTR_ST_ADOPTED);

	/* Without cascade the bridge STP state is left alone */
	write_text(zm, "config zmesh 'global'\n\toption enabled '0'\n\toption role 'agent'\n");
	(void)unlink(st);
	write_text(stp, "0\n");
	zmesh_fttr_adopt_tick(&fc, &ag, 60000ULL, &reopen);
	read_flag(stp, flag, sizeof(flag));
	assert(flag[0] == '0');

	(void)rmdir(p);
	(void)unlink(zm);
	printf("[PASS] T7: fttr_cascade lifts only the Master yield verified\n");
}

/* Boot race: L2BR follows /tmp/zte-pon-fttr.state once pon is bridged */
static void test_t8_l2br_from_state_file(const char *root)
{
	static struct zmesh_fttr_adopt_ctx fc;
	char p[256], l2br[256], stf[256], flag[8];

	(void)snprintf(p, sizeof(p), "%s/sys/module/npu_pon/parameters", root); mkdir_p(p);
	(void)snprintf(l2br, sizeof(l2br), "%s/l2br_gpon_untagged", p);
	(void)snprintf(stf, sizeof(stf), "%s/tmp/zte-pon-fttr.state", root);
	write_text(l2br, "N\n");
	(void)unlink(stf);

	zmesh_fttr_adopt_init(&fc, "br-lan", true, false, false);
	zmesh_fttr_adopt_set_paths(&fc, root, NULL);

	/* pon not bridged yet: nothing decided even with an authenticated master */
	write_text(stf, "ACTION=fttr_ready\nIFNAME=pon\nPON_MODE=gpon\n"
			"OLT_EQUIPMENT_ID=ZWRT-FTTR\nAUTH_STATUS=1\n");
	assert(zmesh_fttr_sync_l2br(&fc) == 0);

	(void)snprintf(p, sizeof(p), "%s/sys/class/net/br-lan/brif/pon", root); mkdir_p(p);
	assert(zmesh_fttr_sync_l2br(&fc) == 'Y');
	read_flag(l2br, flag, sizeof(flag));
	assert(flag[0] == 'Y');

	write_text(stf, "ACTION=fttr_ready\nOLT_EQUIPMENT_ID=ZWRT-FTTR\nAUTH_STATUS=0\n");
	assert(zmesh_fttr_sync_l2br(&fc) == 'N');
	read_flag(l2br, flag, sizeof(flag));
	assert(flag[0] == 'N');

	write_text(stf, "ACTION=fttr_ready\nOLT_EQUIPMENT_ID=C600-OLT\nAUTH_STATUS=1\n");
	assert(zmesh_fttr_sync_l2br(&fc) == 'N');

	write_text(stf, "ACTION=fttr_down\nOLT_EQUIPMENT_ID=ZWRT-FTTR\nAUTH_STATUS=0\n");
	assert(zmesh_fttr_sync_l2br(&fc) == 'N');

	write_text(l2br, "Y\n");
	(void)unlink(stf);
	assert(zmesh_fttr_sync_l2br(&fc) == 0);
	read_flag(l2br, flag, sizeof(flag));
	assert(flag[0] == 'Y');

	(void)rmdir(p);
	write_text(l2br, "N\n");
	printf("[PASS] T8: npu_pon L2BR follows zte-pon-fttr.state after late bridging verified\n");
}

/*
 * (D) Explicit unbind (upstream API): the shell restores the backup, gives
 * the LAN its rescue address and WAN back, sets user_disabled before pon
 * leaves the bridge and L2BR N after it; the sandbox run only disarms the
 * 2PC sentinel.
 */
static void test_t9_unbind_restore(const char *root)
{
	static struct zmesh_fttr_adopt_ctx fc;
	static char sh[3584];
	char p[256];
	const char *ud, *cm, *nm;

	(void)snprintf(p, sizeof(p), "%s/etc/zte-mesh-net-pending", root);
	write_text(p, "reason=fttr_scheme_a\n");
	zmesh_fttr_adopt_init(&fc, "br-lan", true, false, false);
	zmesh_fttr_adopt_set_paths(&fc, root, NULL);
	assert(zmesh_fttr_unbind_script(&fc, sh, sizeof(sh)));
	assert(zmesh_fttr_unbind(&fc));
	assert(fc.state == ZMESH_FTTR_ST_YIELDED);
	assert(access(p, F_OK) != 0);

	assert(strstr(sh, "BR='br-lan'; PON='pon';") != NULL);
	assert(strstr(sh, "/etc/zmesh-adopt-backup") != NULL);
	assert(strstr(sh, "del_list network.@device[$i].ports=\"$PON\"") != NULL);
	assert(strstr(sh, "network.lan.ipaddr='192.168.1.1'") != NULL);
	assert(strstr(sh, "dhcp.lan.dhcpv4='server'") != NULL);
	assert(strstr(sh, "uci -q delete network.wan.auto") != NULL);
	assert(strstr(sh, "uci -q delete network.wan6.auto") != NULL);
	assert(strstr(sh, "/etc/init.d/dropbear reload") != NULL);
	assert(strstr(sh, "/etc/init.d/firewall reload") != NULL);
	assert(strstr(sh, "zte_mesh.global.user_disabled='1'") != NULL);
	/* pon: fttr_slave as before the adoption, never the whole file */
	assert(strstr(sh, "pon.main.fttr_slave=\"${PON_FS:-0}\"") != NULL);
	assert(strstr(sh, "zmesh zte_mesh; do") != NULL);
	/* user_disabled committed before pon leaves the bridge; L2BR N after it */
	ud = strstr(sh, "zmesh.global.user_disabled='1'");
	nm = strstr(sh, "nomaster");
	assert(ud != NULL && nm != NULL && ud < nm);
	cm = strstr(nm, "echo N >");
	assert(cm != NULL && strstr(nm, "l2br_gpon_untagged") != NULL);

	/*
	 * Default Wi-Fi names: live security saved before the backup restore,
	 * names after user_disabled is committed and before any reload.
	 */
	cm = strstr(sh, "cp -f /etc/config/wireless /tmp/zmesh-unbind-pre/wireless");
	assert(cm != NULL && cm < strstr(sh, "/etc/zmesh-adopt-backup"));
	cm = strstr(sh, "$W --keep-from /tmp/zmesh-unbind-pre");
	assert(cm != NULL && strstr(sh, "W=/usr/libexec/zmesh/wifi-default-names;") < cm);
	assert(ud < cm && cm < nm);
	assert(strstr(cm, "rm -rf /tmp/zmesh-unbind-pre;") != NULL);
	assert(strstr(sh, "/etc/init.d/dnsmasq restart") > cm);
	assert(strstr(cm, "/sbin/wifi reload") != NULL);

	/* A bridge name that is no safe ifname falls back to br-lan */
	zmesh_fttr_adopt_init(&fc, "br-lan;reboot", true, false, false);
	zmesh_fttr_adopt_set_paths(&fc, root, NULL);
	assert(zmesh_fttr_unbind_script(&fc, sh, sizeof(sh)));
	assert(strstr(sh, "reboot") == NULL);
	printf("[PASS] T9: FTTR unbind script (rescue IP, WAN auto, user_disabled before un-bridging, L2BR N, default Wi-Fi names) verified\n");
}

/*
 * (D) ISP-WAN guard: only a routed WAN on pon.<vid> blocks. The FTTR
 * management VLAN of a ZWRT master (zte-pon-mgmt pon_mgmt on pon.<vid>,
 * defaultroute 0, tagged zte_pon_mgmt) and bridged VLANs never do.
 */
static void test_t10_isp_wan_guard_mgmt_vlan(const char *root)
{
	static struct zmesh_fttr_adopt_ctx fc;
	char p[256], net[256], zm[256], zt[256], reason[96];
	static const char mgmt[] =
		"config interface 'lan'\n\toption device 'br-lan'\n\toption proto 'dhcp'\n\n"
		"config device 'pon_mgmt_dev'\n\toption zte_pon_mgmt '1'\n\toption type '8021q'\n"
		"\toption ifname 'pon'\n\toption vid '4000'\n\toption name 'pon.4000'\n\n"
		"config interface 'pon_mgmt'\n\toption zte_pon_mgmt '1'\n\toption device 'pon.4000'\n"
		"\toption proto 'dhcp'\n\toption defaultroute '0'\n\toption peerdns '0'\n";

	(void)snprintf(net, sizeof(net), "%s/etc/config/network", root);
	(void)snprintf(zm, sizeof(zm), "%s/etc/config/zmesh", root);
	(void)snprintf(zt, sizeof(zt), "%s/etc/config/zte_mesh", root);
	write_text(zm, "config zmesh 'global'\n\toption enabled '0'\n\toption role 'agent'\n");
	write_text(zt, "config mesh 'global'\n\toption enabled '0'\n");
	(void)snprintf(p, sizeof(p), "%s/sys/class/net/pppoe-wan/carrier", root);
	write_text(p, "0\n");
	(void)snprintf(p, sizeof(p), "%s/sys/class/net/pon.4000", root); mkdir_p(p);
	(void)snprintf(p, sizeof(p), "%s/sys/class/net/pon.4000/carrier", root);
	write_text(p, "1\n");
	(void)snprintf(p, sizeof(p), "%s/sys/class/net/pon.46", root); mkdir_p(p);
	(void)snprintf(p, sizeof(p), "%s/sys/class/net/pon.46/carrier", root);
	write_text(p, "1\n");

	zmesh_fttr_adopt_init(&fc, "br-lan", true, false, false);
	zmesh_fttr_adopt_set_paths(&fc, root, NULL);

	/* No network config: a pon.<vid> carrier alone is no ISP WAN */
	(void)unlink(net);
	assert(zmesh_fttr_check_l2(&fc, reason, sizeof(reason)));

	/* Management VLAN up (the bench slave after an unbind) */
	write_text(net, mgmt);
	assert(zmesh_fttr_check_l2(&fc, reason, sizeof(reason)));

	/* Untagged copy with defaultroute 0 is skipped by the zte-core rule */
	write_text(net, "config interface 'hostvlan'\n\toption device 'pon.4000'\n"
		   "\toption proto 'dhcp'\n\toption defaultroute '0'\n");
	assert(zmesh_fttr_check_l2(&fc, reason, sizeof(reason)));

	/* An interface on the device a tagged device section names is skipped */
	write_text(net, "config device\n\toption zte_pon_mgmt '1'\n\toption name 'pon.4000'\n\n"
		   "config interface 'other'\n\toption device 'pon.4000'\n\toption proto 'dhcp'\n");
	assert(zmesh_fttr_check_l2(&fc, reason, sizeof(reason)));

	/* Routed ISP WAN on pon.46 next to the management VLAN blocks */
	{
		static char buf[1024];

		(void)snprintf(buf, sizeof(buf), "%s\nconfig interface 'wan'\n"
			       "\toption device 'pon.46'\n\toption proto 'dhcp'\n", mgmt);
		write_text(net, buf);
		assert(!zmesh_fttr_check_l2(&fc, reason, sizeof(reason)));
		assert(strcmp(reason, "active ISP pppoe/pon.vlan WAN") == 0);

		/* ... but not while its carrier is down, nor when switched off */
		(void)snprintf(p, sizeof(p), "%s/sys/class/net/pon.46/carrier", root);
		write_text(p, "0\n");
		assert(zmesh_fttr_check_l2(&fc, reason, sizeof(reason)));
		write_text(p, "1\n");
		(void)snprintf(buf, sizeof(buf), "%s\nconfig interface 'wan'\n"
			       "\toption device 'pon.46'\n\toption proto 'dhcp'\n"
			       "\toption auto '0'\n", mgmt);
		write_text(net, buf);
		assert(zmesh_fttr_check_l2(&fc, reason, sizeof(reason)));
	}

	/* IPTV-style bridge port, and a reserved name, are no WAN */
	write_text(net, "config interface 'wan'\n\toption device 'pon.46'\n\toption proto 'static'\n");
	assert(!zmesh_fttr_check_l2(&fc, reason, sizeof(reason)));
	(void)snprintf(p, sizeof(p), "%s/sys/class/net/pon.46/brport", root); mkdir_p(p);
	assert(zmesh_fttr_check_l2(&fc, reason, sizeof(reason)));
	(void)rmdir(p);
	write_text(net, "config interface 'iptv'\n\toption device 'pon.46'\n\toption proto 'dhcp'\n");
	assert(zmesh_fttr_check_l2(&fc, reason, sizeof(reason)));

	/* A wan on bare pon (what an adoption bridges) does not block */
	(void)snprintf(p, sizeof(p), "%s/sys/class/net/pon/carrier", root);
	write_text(p, "1\n");
	write_text(net, "config interface 'wan'\n\toption device 'pon'\n\toption proto 'dhcp'\n");
	assert(zmesh_fttr_check_l2(&fc, reason, sizeof(reason)));

	/* PPPoE WAN on a PON VLAN: the pppoe-<iface> netdev carries the state */
	write_text(net, "config interface 'wan'\n\toption device 'pon.35'\n\toption proto 'pppoe'\n");
	assert(zmesh_fttr_check_l2(&fc, reason, sizeof(reason)));
	(void)snprintf(p, sizeof(p), "%s/sys/class/net/pppoe-wan/carrier", root);
	write_text(p, "1\n");
	assert(!zmesh_fttr_check_l2(&fc, reason, sizeof(reason)));
	write_text(p, "0\n");

	/* Names and uci booleans as zte-core reads them: any case */
	write_text(net, "config interface 'IPTV_46'\n\toption device 'pon.46'\n\toption proto 'dhcp'\n");
	assert(zmesh_fttr_check_l2(&fc, reason, sizeof(reason)));
	write_text(net, "config interface 'LAN2'\n\toption device 'pon.46'\n\toption proto 'dhcp'\n");
	assert(zmesh_fttr_check_l2(&fc, reason, sizeof(reason)));
	write_text(net, "config interface 'pon_MGMT'\n\toption device 'pon.46'\n\toption proto 'dhcp'\n");
	assert(zmesh_fttr_check_l2(&fc, reason, sizeof(reason)));
	write_text(net, "config interface 'wan'\n\toption device 'pon.46'\n\toption proto 'dhcp'\n"
		   "\toption auto 'False'\n");
	assert(zmesh_fttr_check_l2(&fc, reason, sizeof(reason)));
	write_text(net, "config interface 'wan'\n\toption device 'pon.46'\n\toption proto 'dhcp'\n"
		   "\toption disabled 'YES'\n");
	assert(zmesh_fttr_check_l2(&fc, reason, sizeof(reason)));
	write_text(net, "config device\n\toption zte_pon_mgmt 'On'\n\toption name 'pon.46'\n\n"
		   "config interface 'other'\n\toption device 'pon.46'\n\toption proto 'dhcp'\n");
	assert(zmesh_fttr_check_l2(&fc, reason, sizeof(reason)));
	/* zte-core matches the reserved names as prefixes only */
	write_text(net, "config interface 'wan_iptv'\n\toption device 'pon.46'\n\toption proto 'dhcp'\n");
	assert(!zmesh_fttr_check_l2(&fc, reason, sizeof(reason)));

	/* A routed WAN after more than 16 interface sections still blocks */
	{
		static char buf[4096];
		size_t off = 0U;
		int k;

		for (k = 0; k < 24; ++k)
			off += (size_t)snprintf(buf + off, sizeof(buf) - off,
						"config interface 'lan%d'\n\toption device 'br-lan%d'\n"
						"\toption proto 'static'\n\n", k, k);
		(void)snprintf(buf + off, sizeof(buf) - off,
			       "config interface 'wan'\n\toption device 'pon.46'\n\toption proto 'dhcp'\n");
		write_text(net, buf);
		assert(!zmesh_fttr_check_l2(&fc, reason, sizeof(reason)));
		assert(strcmp(reason, "active ISP pppoe/pon.vlan WAN") == 0);

		/* A management device declared after the interface on it */
		(void)snprintf(buf, sizeof(buf),
			       "config interface 'other'\n\toption device 'pon.46'\n\toption proto 'dhcp'\n\n"
			       "config device\n\toption zte_fttr_mgmt '1'\n\toption name 'pon.46'\n");
		write_text(net, buf);
		assert(zmesh_fttr_check_l2(&fc, reason, sizeof(reason)));
	}

	(void)unlink(net);
	(void)unlink(zm);
	write_text(zt, "config mesh 'global'\n\toption enabled '0'\n\toption role 'auto'\n");
	printf("[PASS] T10: ISP-WAN guard ignores the FTTR management VLAN, blocks a routed PON WAN\n");
}

static void test_t11_fttr_hardening_and_slave_yield_fix(const char *root)
{
	struct zmesh_fttr_adopt_ctx fc;
	struct zmesh_fttr_l1_info l1;
	char p[256], reason[96], script[3584], tok[64];
	char sock[96];
	pid_t pid;

	/* 1. #398 regression fix: adopted FTTR slave (enabled=0 + fttr_slave=1) MUST NOT yield */
	(void)snprintf(p, sizeof(p), "%s/etc/config", root);
	mkdir_p(p);
	(void)snprintf(p, sizeof(p), "%s/etc/config/zte_mesh", root);
	unlink(p);
	(void)snprintf(p, sizeof(p), "%s/etc/config/prplmesh", root);
	unlink(p);
	(void)snprintf(p, sizeof(p), "%s/etc/config/zte_fttr", root);
	unlink(p);
	(void)snprintf(p, sizeof(p), "%s/etc/config/zmesh", root);
	write_text(p,
		   "config zmesh 'global'\n"
		   "\toption enabled '0'\n"
		   "\toption role 'agent'\n"
		   "\toption fttr_slave '1'\n");
	zmesh_fttr_adopt_init(&fc, "br-lan", true, true, false);
	zmesh_fttr_adopt_set_paths(&fc, root, "/tmp/nonexistent-pond.sock");
	assert(!zmesh_fttr_should_yield(&fc, reason, sizeof(reason)));

	/* 2. Standalone disabled zmesh (enabled=0, no fttr_slave) MUST still yield (#398 guard) */
	write_text(p,
		   "config zmesh 'global'\n"
		   "\toption enabled '0'\n"
		   "\toption role 'controller'\n");
	assert(zmesh_fttr_should_yield(&fc, reason, sizeof(reason)));
	assert(strstr(reason, "enabled=0") != NULL);

	/* 3. user_disabled=1 MUST ALWAYS yield, even when fttr_slave=1 */
	write_text(p,
		   "config zmesh 'global'\n"
		   "\toption enabled '0'\n"
		   "\toption role 'agent'\n"
		   "\toption fttr_slave '1'\n"
		   "\toption user_disabled '1'\n");
	assert(zmesh_fttr_should_yield(&fc, reason, sizeof(reason)));
	assert(strstr(reason, "user_disabled=1") != NULL);

	/* 4. read_mesh_option prefers zmesh over zte_mesh for L2 auto_adopt_fttr */
	write_text(p,
		   "config zmesh 'global'\n"
		   "\toption enabled '1'\n"
		   "\toption role 'agent'\n"
		   "\toption auto_adopt_fttr '0'\n");
	assert(!zmesh_fttr_check_l2(&fc, reason, sizeof(reason)));
	assert(strstr(reason, "auto_adopt_fttr=0") != NULL);

	/* 5. fttr_cascade=1 allows daisy-chain even when local zte-fttrd master is active */
	write_text(p,
		   "config zmesh 'global'\n"
		   "\toption enabled '1'\n"
		   "\toption role 'agent'\n"
		   "\toption fttr_cascade '1'\n");
	(void)snprintf(p, sizeof(p), "%s/tmp", root);
	mkdir_p(p);
	(void)snprintf(p, sizeof(p), "%s/tmp/zte_fttrd.status", root);
	write_text(p, "{\"laser_on\":true,\"online_count\":1}\n");
	assert(zmesh_fttr_cascade_enabled(&fc));
	assert(!zmesh_fttr_should_yield(&fc, reason, sizeof(reason)));
	unlink(p);

	/* 6. L1 authentication_status gate: 0/2/3 reject, 1/null/absent accept */
	(void)snprintf(sock, sizeof(sock), "/tmp/test-pond-auth-%ld.sock", (long)getpid());
	pid = start_mock_pond(
		sock,
		"{\"olt_vendor_id\":\"ZTEG\",\"olt_equipment_id\":\"ZWRT-FTTR-G7615\",\"sn\":\"ZTEG12345678\",\"authentication_status\":0}\n",
		"{\"service_ready\":true}\n");
	zmesh_fttr_adopt_set_paths(&fc, root, sock);
	assert(!zmesh_fttr_check_l1(&fc, &l1));
	assert(l1.pond_reachable && l1.is_zwrt_fttr && l1.service_ready && !l1.auth_ok);
	stop_mock_pond(pid, sock);

	pid = start_mock_pond(
		sock,
		"{\"olt_vendor_id\":\"ZTEG\",\"olt_equipment_id\":\"ZWRT-FTTR-G7615\",\"sn\":\"ZTEG12345678\",\"authentication_status\":1}\n",
		"{\"service_ready\":true}\n");
	assert(zmesh_fttr_check_l1(&fc, &l1));
	assert(l1.auth_ok);
	stop_mock_pond(pid, sock);

	/* 7. Token sanitizer strips quotes/backslashes/control chars */
	(void)snprintf(tok, sizeof(tok), "ZWRT\"FTTR\\X\x01'ok`  ");
	zmesh_fttr_sanitize_token(tok);
	assert(strcmp(tok, "ZWRTFTTRXok") == 0);

	/* 8. Unbind script respects fc->bridge, preserves backup role, defers reload */
	zmesh_fttr_adopt_init(&fc, "br-mesh0", true, true, false);
	zmesh_fttr_adopt_set_paths(&fc, root, sock);
	assert(zmesh_fttr_unbind_script(&fc, script, sizeof(script)));
	assert(strstr(script, "BR='br-mesh0'") != NULL);
	assert(strstr(script, "user_disabled='1'") != NULL);
	assert(strstr(script, "sleep 1; /etc/init.d/dnsmasq restart") != NULL);
	assert(strstr(script, "zmesh.global.role='controller'") == NULL);
	assert(zmesh_fttr_unbind(&fc));
	assert(fc.state == ZMESH_FTTR_ST_YIELDED);
	zmesh_fttr_adopt_close(&fc);

	printf("[PASS] T11: FTTR hardening (#387) & #398 slave-yield regression fix verified\n");
}

int main(void)
{
	char root[96];

	(void)snprintf(root, sizeof(root), "/tmp/zmesh-zwrt-fttr-test-%ld", (long)getpid());
	mkdir_p(root);

	test_t1_ieee1905_standard_tlvs_and_wsc();
	test_t2_zwrt_backend_probe_apply_rollback(root);
#ifndef ZMESH_NO_WSC
	test_t2b_per_band_m2(root);
#endif
	test_t3_l1_isp_pon_rejection_and_l2_guards(root);
	test_t4_l3_scheme_a_handshake_adopt_confirm_and_rollback(root);
	test_t5_l1_auth_gate_and_sanitize(root);
	test_t6_l2_guard_zmesh_first(root);
	test_t7_cascade_yield_and_stp(root);
	test_t8_l2br_from_state_file(root);
	test_t9_unbind_restore(root);
	test_t10_isp_wan_guard_mgmt_vlan(root);
	test_t11_fttr_hardening_and_slave_yield_fix(root);

	printf("[PASS] All ZWRT + FTTR Scheme A counter-proof tests passed!\n");
	return 0;
}
