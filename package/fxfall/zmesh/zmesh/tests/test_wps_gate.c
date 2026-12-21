// SPDX-License-Identifier: GPL-2.0-only
/*
 * WSC M1 gate (--wps-gate): an enrolled AL MAC is honoured only on the
 * bridge port it was enrolled on (or a trusted port). Builds zmeshd_main.c
 * in with main renamed and fakes the bridge FDB in a directory reached from
 * /sys/class/net/ by a relative bridge name (Linux only).
 */
#define main zmeshd_main_real
#include "../src/daemon/zmeshd_main.c"
#undef main

#include <assert.h>
#include <sys/stat.h>

#define TDIR "/tmp/zwg"

static const uint8_t MAC_A[6] = { 0x02, 0, 0, 0, 0, 0x0a };
static const uint8_t MAC_B[6] = { 0x02, 0, 0, 0, 0, 0x0b };
static const uint8_t MAC_C[6] = { 0x02, 0, 0, 0, 0, 0x0c };
static const uint8_t MAC_X[6] = { 0x02, 0, 0, 0, 0, 0xee };	/* not in the FDB */

static void put(const char *path, const void *buf, size_t len)
{
	FILE *f = fopen(path, "w");

	assert(f);
	assert(fwrite(buf, 1U, len, f) == len);
	fclose(f);
}

static void fdb_rec(uint8_t rec[16], const uint8_t mac[6], uint8_t port)
{
	memset(rec, 0, 16U);
	memcpy(rec, mac, 6U);
	rec[6] = port;
}

static void setup_fdb(void)
{
	uint8_t recs[48];
	const char *ports[] = { "lan1", "lan2", "fttr0" };
	char p[160];
	size_t i;

	if (system("rm -rf " TDIR) != 0)
		abort();
	assert(mkdir(TDIR, 0700) == 0);
	assert(mkdir(TDIR "/br", 0700) == 0);
	assert(mkdir(TDIR "/br/brif", 0700) == 0);
	fdb_rec(recs, MAC_A, 1);
	fdb_rec(recs + 16, MAC_B, 2);
	fdb_rec(recs + 32, MAC_C, 3);
	put(TDIR "/br/brforward", recs, sizeof(recs));
	for (i = 0U; i < 3U; ++i) {
		char num[4];

		(void)snprintf(p, sizeof(p), TDIR "/br/brif/%s", ports[i]);
		assert(mkdir(p, 0700) == 0);
		(void)snprintf(p, sizeof(p), TDIR "/br/brif/%s/port_no", ports[i]);
		(void)snprintf(num, sizeof(num), "%zu\n", i + 1U);
		put(p, num, strlen(num));
	}
}

int main(void)
{
	struct zmeshd_state *st = calloc(1U, sizeof(*st));
	char line[64];
	FILE *f;

	assert(st);
	setup_fdb();
	/* /sys/class/net/../../../../tmp/... */
	(void)snprintf(st->bridge, sizeof(st->bridge), "../../../..%s/br", TDIR);
	assert(strlen(st->bridge) < sizeof(st->bridge) - 1U);
	(void)snprintf(st->enroll_path, sizeof(st->enroll_path), "%s/enrolled", TDIR);
	(void)snprintf(st->trusted_ports[0], IFNAMSIZ, "fttr0");
	st->trusted_count = 1U;
	st->wps_gate = true;

	/* an older enroll file: MAC only */
	put(st->enroll_path, "02:00:00:00:00:0a\n", 18U);
	enrolled_load(st);
	assert(st->enrolled_count == 1U && st->enrolled_port[0][0] == '\0');

	/* first M1 after the upgrade records the port it came in on */
	assert(wsc_m1_admit(st, MAC_A, MAC_A));
	assert(strcmp(st->enrolled_port[0], "lan1") == 0);
	/* another LAN host claiming A's AL MAC: refused */
	assert(!wsc_m1_admit(st, MAC_B, MAC_A));
	/* A itself again: admitted */
	assert(wsc_m1_admit(st, MAC_A, MAC_A));
	/* a frame the FDB cannot place: as before */
	assert(wsc_m1_admit(st, MAC_X, MAC_A));
	/* unknown agent on a LAN port, window closed: refused, not enrolled */
	assert(!wsc_m1_admit(st, MAC_B, MAC_B));
	assert(enrolled_idx(st, MAC_B) < 0);
	/* unknown agent on the trusted port: auto-enrolled there */
	assert(wsc_m1_admit(st, MAC_C, MAC_C));
	assert(enrolled_idx(st, MAC_C) == 1 && strcmp(st->enrolled_port[1], "fttr0") == 0);
	/* pairing window: A moves to lan2 */
	st->pair_until_ms = zmesh_mono_ms() + 60000ULL;
	assert(wsc_m1_admit(st, MAC_B, MAC_A));
	assert(strcmp(st->enrolled_port[0], "lan2") == 0);
	st->pair_until_ms = 0U;
	assert(!wsc_m1_admit(st, MAC_A, MAC_A));
	assert(wsc_m1_admit(st, MAC_B, MAC_A));

	/* the file keeps the ports */
	f = fopen(st->enroll_path, "r");
	assert(f && fgets(line, sizeof(line), f));
	assert(strcmp(line, "02:00:00:00:00:0a lan2\n") == 0);
	fclose(f);
	st->enrolled_count = 0U;
	memset(st->enrolled_port, 0, sizeof(st->enrolled_port));
	enrolled_load(st);
	assert(st->enrolled_count == 2U && strcmp(st->enrolled_port[0], "lan2") == 0 &&
	       strcmp(st->enrolled_port[1], "fttr0") == 0);
	enrolled_remove(st, MAC_A);
	assert(st->enrolled_count == 1U && strcmp(st->enrolled_port[0], "fttr0") == 0);

	/* OEM (ZTE ACD) queries: same rule by frame source, nothing enrolled */
	assert(host_peer_admitted(st, MAC_C));		/* trusted port */
	assert(!host_peer_admitted(st, MAC_B));		/* LAN, not enrolled */
	assert(enrolled_idx(st, MAC_B) < 0);
	enrolled_add(st, MAC_B, "lan2");
	assert(host_peer_admitted(st, MAC_B));
	/* a port-less entry is answered, and a query does not bind it */
	st->enrolled_port[enrolled_idx(st, MAC_B)][0] = '\0';
	assert(host_peer_admitted(st, MAC_B));
	assert(st->enrolled_port[enrolled_idx(st, MAC_B)][0] == '\0');
	assert(!host_peer_admitted(st, MAC_X));		/* unplaced, not enrolled */

	/* gate off: everything goes */
	st->wps_gate = false;
	assert(wsc_m1_admit(st, MAC_B, MAC_A));
	assert(host_peer_admitted(st, MAC_X));

	free(st);
	if (system("rm -rf " TDIR) != 0)
		abort();
	printf("test_wps_gate: ok\n");
	return 0;
}
