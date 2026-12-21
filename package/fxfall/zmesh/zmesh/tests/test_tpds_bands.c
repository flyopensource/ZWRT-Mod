/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * test_tpds_bands.c — wireless JSON pushed to TP-Link REs: with dual-band
 * unification off, TP smart connect (wlan_bs) is switched off (also when 5G
 * has the 2.4G values) and wlan_host_5g carries the 5G SSID/key; with it on
 * the output is the single-SSID layout.
 */
#include "../src/modules/proto_tplink_tpds.c"

#include <assert.h>
#include <stdio.h>

static char g_buf[4096];

int main(void)
{
	struct zmesh_mod_host_api host;
	int n;

	memset(&host, 0, sizeof(host));
	(void)snprintf(host.ssid, sizeof(host.ssid), "Home");
	(void)snprintf(host.passphrase, sizeof(host.passphrase), "pass-2g-123");
	host.akm_mask = ZMESH_AKM_PSK2_SAE;

	/* Unified: both bands and wlan_bs on the 2.4G values, bs on */
	n = tp_build_wireless_json(&host, false, false, false, g_buf, sizeof(g_buf));
	assert(n > 0);
	assert(strstr(g_buf, "\"wlan_bs\":{\"bs_enable\":\"1\"") != NULL);
	assert(strstr(g_buf, "\"wlan_host_5g\":{\"enable\":\"1\",\"ssid\":\"Home\"") != NULL);
	assert(strstr(g_buf, "pass-5g") == NULL);

	/* Split band with the 2.4G values on 5G: same SSID, smart connect off (upstream rule) */
	host.split_band = true;
	(void)snprintf(host.ssid_5g, sizeof(host.ssid_5g), "Home");
	(void)snprintf(host.passphrase_5g, sizeof(host.passphrase_5g), "pass-2g-123");
	host.akm_mask_5g = ZMESH_AKM_PSK2_SAE;
	n = tp_build_wireless_json(&host, false, false, false, g_buf, sizeof(g_buf));
	assert(n > 0);
	assert(strstr(g_buf, "\"wlan_bs\":{\"bs_enable\":\"0\"") != NULL);

	/* Own 5G: wlan_host_5g gets it, smart connect off */
	(void)snprintf(host.ssid_5g, sizeof(host.ssid_5g), "Home-5G");
	(void)snprintf(host.passphrase_5g, sizeof(host.passphrase_5g), "pass-5g-456");
	host.akm_mask_5g = ZMESH_AKM_PSK2;
	n = tp_build_wireless_json(&host, false, false, false, g_buf, sizeof(g_buf));
	assert(n > 0);
	assert(strstr(g_buf, "\"wlan_bs\":{\"bs_enable\":\"0\"") != NULL);
	assert(strstr(g_buf, "\"wlan_host_2g\":{\"enable\":\"1\",\"ssid\":\"Home\","
			     "\"ssidbrd\":\"1\",\"encryption\":\"1\",\"key\":\"pass-2g-123\","
			     "\"auth\":\"3\"") != NULL);
	assert(strstr(g_buf, "\"wlan_host_5g\":{\"enable\":\"1\",\"ssid\":\"Home-5G\","
			     "\"ssidbrd\":\"1\",\"encryption\":\"1\",\"key\":\"pass-5g-456\","
			     "\"auth\":\"0\"") != NULL);

	/* M8 layout and the bands-only set follow the same per-band values */
	n = tp_build_wireless_json(&host, true, false, false, g_buf, sizeof(g_buf));
	assert(n > 0 && strstr(g_buf, "\"ssid\":\"Home-5G\"") != NULL);
	n = tp_build_wireless_json(&host, false, false, true, g_buf, sizeof(g_buf));
	assert(n > 0 && strstr(g_buf, "wlan_bs") == NULL);
	assert(strstr(g_buf, "\"wlan_host_5g\":{\"enable\":\"1\",\"ssid\":\"Home-5G\"") != NULL);

	printf("test_tpds_bands: OK\n");
	return 0;
}
