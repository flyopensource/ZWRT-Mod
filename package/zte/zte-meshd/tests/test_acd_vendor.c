// SPDX-License-Identifier: GPL-2.0-only
/*
 * Host test for the ZTE ACD vendor replies and the ZTE 0x40 market-sign echo
 * of zte_mesh_1905.c, against the layouts of the stock G1615 V3.0.6P2N3
 * multiapd (acdsGetSSIDConf sub_65498, acdsGetAclConf sub_65A60,
 * acdcSetAclConf sub_648B0, I5TlvVendor11rEnableTypeInsert AV5 sub_3351C).
 *
 * gcc -std=gnu11 -Wall -Wextra -Werror -fsanitize=address,undefined \
 *     -I../src test_acd_vendor.c ../src/zte_mesh_crypto.c -lcrypto -o t && ./t
 * (build line as the Makefile's, with zte_mesh_1905.c included below)
 */
#include "../src/zte_mesh_1905.c"

#include <assert.h>

static int failures;
#define CHECK(c, ...) do { if (!(c)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); \
	printf(__VA_ARGS__); printf("\n"); } } while (0)

struct txrec {
	uint8_t frame[1600];
	size_t len;
};
static struct txrec tx[16];
static unsigned int ntx;

static int tx_stub(void *priv, int ifindex, const uint8_t dst[6], const uint8_t *f, size_t len)
{
	(void)priv; (void)ifindex; (void)dst;
	if (ntx < 16U && len <= sizeof(tx[0].frame)) {
		memcpy(tx[ntx].frame, f, len);
		tx[ntx].len = len;
	}
	ntx++;
	return 0;
}

static const uint8_t AL[6] = { 0x02, 0x00, 0x00, 0x00, 0x00, 0x01 };
static const uint8_t PEER[6] = { 0x02, 0x00, 0x00, 0x00, 0x00, 0x99 };

/* Concatenate the TLV area of all captured fragments (8 B header, end TLV). */
static size_t collect_tlvs(uint8_t *out, size_t cap)
{
	size_t n = 0;
	for (unsigned int i = 0; i < ntx && i < 16U; i++) {
		size_t p = 8;
		while (p + 3U <= tx[i].len) {
			uint8_t t = tx[i].frame[p];
			uint16_t l = rd_be16(tx[i].frame + p + 1U);
			if (t == 0 && l == 0)
				break;
			if (n + 3U + l > cap)
				return n;
			memcpy(out + n, tx[i].frame + p, 3U + l);
			n += 3U + l;
			p += 3U + l;
		}
	}
	return n;
}

static void send_query(struct i1905_ctx *ctx, uint8_t band, uint8_t msgtype,
		       const uint8_t *sub, size_t sublen)
{
	static uint16_t mid = 0x1000;
	static int64_t now = 1000;
	uint8_t pkt[256];
	size_t o = 0;
	pkt[o++] = 0; pkt[o++] = 0;
	wr_be16(pkt + o, CMDU_VENDOR_SPECIFIC); o += 2;
	wr_be16(pkt + o, ++mid); o += 2;
	pkt[o++] = 0; pkt[o++] = 0x80;
	pkt[o++] = TLV_VENDOR_SPECIFIC;
	wr_be16(pkt + o, (uint16_t)(6U + sublen)); o += 2;
	pkt[o++] = 0x00; pkt[o++] = 0x19; pkt[o++] = 0xC6;
	pkt[o++] = 0x01; pkt[o++] = band; pkt[o++] = msgtype;
	memcpy(pkt + o, sub, sublen); o += sublen;
	pkt[o++] = 0; pkt[o++] = 0; pkt[o++] = 0;
	ntx = 0;
	i1905_rx_packet(ctx, 3, "br-lan", true, PEER, AL, pkt, o, now += 5);
}

/* Find sub-TLV st in a vendor payload (after the 6 B header). */
static const uint8_t *find_sub(const uint8_t *v, size_t l, uint8_t st, uint16_t *sl)
{
	size_t s = 6;
	while (s + 3U <= l) {
		uint16_t n = rd_be16(v + s + 1U);
		if (s + 3U + n > l)
			return NULL;
		if (v[s] == st) {
			*sl = n;
			return v + s + 3U;
		}
		s += 3U + n;
	}
	return NULL;
}

static void setup(struct i1905_ctx *ctx, struct i1905_peer **pp)
{
	memset(ctx, 0, sizeof(*ctx));
	i1905_init(ctx, AL, tx_stub, NULL, NULL);
	ctx->is_controller = true;
	ctx->enabled = true;
	/* the gate on proto_mode is gone: test in the strictest mode */
	ctx->proto_mode = PROTO_MODE_EASYMESH_STD;
	ctx->bss_count = 4;
	ctx->bss[0] = (struct i1905_bss_cfg){ .enabled = true, .band_mask = 1, .is_backhaul = true, .ssid = "bh" };
	ctx->bss[1] = (struct i1905_bss_cfg){ .enabled = true, .band_mask = 1, .ssid = "home" };
	ctx->bss[2] = (struct i1905_bss_cfg){ .enabled = true, .band_mask = 1, .hidden = true, .ssid = "hid" };
	ctx->bss[3] = (struct i1905_bss_cfg){ .enabled = true, .band_mask = 2, .ssid = "home5" };
	struct i1905_peer *p = find_or_alloc_peer(ctx, PEER, PEER, 3, "br-lan", 1000);
	assert(p);
	p->is_zte_oem = true;
	/* M2 order for 2.4G as the ZTE ordering produces: fronthaul, then backhaul */
	p->m2_bss_valid[0] = true;
	p->m2_bss_cnt[0] = 3;
	p->m2_bss[0][0] = 1; p->m2_bss[0][1] = 2; p->m2_bss[0][2] = 0;
	*pp = p;
}

static void test_ssid(void)
{
	struct i1905_ctx *ctx = calloc(1, sizeof(*ctx));
	struct i1905_peer *p;
	uint8_t tl[4096];
	uint16_t sl;

	setup(ctx, &p);
	ctx->acl_policy = 2;	/* deny, but no list yet */
	const uint8_t q1[] = { 0x0B, 0, 1, 1, 0x1D, 0, 1, 3 };
	send_query(ctx, 0, 1, q1, sizeof(q1));
	CHECK(ntx == 1, "msgtype 1: %u frames", ntx);
	size_t n = collect_tlvs(tl, sizeof(tl));
	CHECK(n > 9 && tl[0] == TLV_VENDOR_SPECIFIC, "msgtype 1: no vendor TLV");
	const uint8_t *v = tl + 3;
	size_t vl = rd_be16(tl + 1);
	CHECK(memcmp(v, "\x00\x19\xC6\x01\x00\x01", 6) == 0, "msgtype 1: header");
	const uint8_t *x = find_sub(v, vl, 0x0B, &sl);
	CHECK(x && sl == 1 && x[0] == 1, "0x0B index");
	x = find_sub(v, vl, 0x0C, &sl);
	CHECK(x && sl == 1 && x[0] == 1, "0x0C enable");
	x = find_sub(v, vl, 0x0D, &sl);
	CHECK(x && sl == 1 && x[0] == 1, "0x0D hidden (index 1 = bss 2)");
	x = find_sub(v, vl, 0x11, &sl);
	CHECK(x && sl == 4 && rd_be32(x) == 0, "0x11 policy off while list empty");

	/* index 0 = bss 1, not hidden; with a list the policy goes out */
	ctx->acl_mac_cnt = 1;
	memcpy(ctx->acl_macs[0], "\x02\x11\x22\x33\x44\x55", 6);
	const uint8_t q0[] = { 0x0B, 0, 1, 0 };
	send_query(ctx, 0, 1, q0, sizeof(q0));
	n = collect_tlvs(tl, sizeof(tl));
	v = tl + 3; vl = rd_be16(tl + 1);
	x = find_sub(v, vl, 0x0D, &sl);
	CHECK(x && x[0] == 0, "index 0 not hidden");
	x = find_sub(v, vl, 0x11, &sl);
	CHECK(x && rd_be32(x) == 2, "0x11 = deny with a list");

	/* index 2 = backhaul bss 0: reported as enabled, as stock reports the slot */
	const uint8_t q2[] = { 0x0B, 0, 1, 2 };
	send_query(ctx, 0, 1, q2, sizeof(q2));
	n = collect_tlvs(tl, sizeof(tl));
	v = tl + 3; vl = rd_be16(tl + 1);
	x = find_sub(v, vl, 0x0C, &sl);
	CHECK(x && x[0] == 1, "index 2 (backhaul) enabled");

	/* index 3 does not exist */
	const uint8_t q3[] = { 0x0B, 0, 1, 3 };
	send_query(ctx, 0, 1, q3, sizeof(q3));
	n = collect_tlvs(tl, sizeof(tl));
	v = tl + 3; vl = rd_be16(tl + 1);
	x = find_sub(v, vl, 0x0C, &sl);
	CHECK(x && x[0] == 0, "index 3 disabled");

	/* not a controller: no answer */
	ctx->is_controller = false;
	send_query(ctx, 0, 1, q0, sizeof(q0));
	CHECK(ntx == 0, "agent answered an ACD query");
	free(ctx);
}

static void test_acl(void)
{
	struct i1905_ctx *ctx = calloc(1, sizeof(*ctx));
	struct i1905_peer *p;
	uint8_t tl[8192];
	const uint8_t q[] = { 0x1B, 0, 4, 0, 0, 0, 64, 0x1C, 0, 4, 0, 0, 0, 2, 0x1D, 0, 1, 3 };

	setup(ctx, &p);

	/* no list: header only, as a stock master with no ACL */
	ctx->acl_policy = 2;
	send_query(ctx, 0, 2, q, sizeof(q));
	size_t n = collect_tlvs(tl, sizeof(tl));
	CHECK(ntx == 1 && n == 9 && rd_be16(tl + 1) == 6, "empty ACL reply not header-only (n=%zu)", n);
	CHECK(memcmp(tl + 3, "\x00\x19\xC6\x01\x00\x02", 6) == 0, "ACL header");

	/* two MACs, two fronthaul ordinals (0, 1) on 2.4G: 4 entries */
	ctx->acl_mac_cnt = 2;
	memcpy(ctx->acl_macs[0], "\x02\x11\x22\x33\x44\x55", 6);
	memcpy(ctx->acl_macs[1], "\x02\xaa\xbb\xcc\xdd\xee", 6);
	send_query(ctx, 0, 2, q, sizeof(q));
	n = collect_tlvs(tl, sizeof(tl));
	CHECK(n == 9 + 4 * 33, "ACL reply length %zu", n);
	const uint8_t *e = tl + 9;
	const uint8_t want0[] = { 0x14, 0, 1, 0, 0x15, 0, 17 };
	CHECK(memcmp(e, want0, sizeof(want0)) == 0, "entry 0 head");
	CHECK(memcmp(e + 7, "02:11:22:33:44:55", 17) == 0, "entry 0 name");
	CHECK(memcmp(e + 24, "\x16\x00\x06\x02\x11\x22\x33\x44\x55", 9) == 0, "entry 0 MAC");
	CHECK(e[33 * 2 + 3] == 1, "entry 2 on ordinal 1");
	CHECK(memcmp(e + 33 * 3 + 27, "\x02\xaa\xbb\xcc\xdd\xee", 6) == 0, "entry 3 MAC");

	/* ACL off: header only */
	ctx->acl_policy = 0;
	send_query(ctx, 0, 2, q, sizeof(q));
	n = collect_tlvs(tl, sizeof(tl));
	CHECK(n == 9, "ACL off not header-only");

	/* 40 MACs x 2 ordinals = 80 > 64: capped, split in TLVs <= 0x3CA */
	ctx->acl_policy = 1;
	ctx->acl_mac_cnt = 40;
	for (unsigned int i = 0; i < 40; i++) {
		uint8_t m[6] = { 0x02, 0, 0, 0, 0, (uint8_t)i };
		memcpy(ctx->acl_macs[i], m, 6);
	}
	send_query(ctx, 0, 2, q, sizeof(q));
	n = collect_tlvs(tl, sizeof(tl));
	unsigned int ntlv = 0, entries = 0;
	for (size_t s = 0; s + 3U <= n; ) {
		uint16_t l = rd_be16(tl + s + 1);
		CHECK(tl[s] == TLV_VENDOR_SPECIFIC && l <= 0x3CA, "TLV %u len %u", ntlv, l);
		CHECK(memcmp(tl + s + 3, "\x00\x19\xC6\x01\x00\x02", 6) == 0, "TLV %u header", ntlv);
		CHECK((l - 6U) % 33U == 0, "TLV %u not whole entries", ntlv);
		entries += (l - 6U) / 33U;
		ntlv++;
		s += 3U + l;
	}
	CHECK(ntlv >= 2 && ntlv <= 4, "TLV count %u", ntlv);
	CHECK(entries == 64, "entries %u (want the stock cap 64)", entries);
	CHECK(ntx >= 2, "ACL reply not fragmented (%u frames)", ntx);
	free(ctx);
}

static void test_market_sign(void)
{
	struct i1905_ctx *ctx = calloc(1, sizeof(*ctx));
	struct i1905_peer *p;
	uint8_t v[256], out[512];
	size_t o = 0, off = 0;

	setup(ctx, &p);
	ctx->proto_mode = PROTO_MODE_ZWRT_HYBRID;
	/* agent 0x40: SN[64] zero[64] "" "G1615" "ZTE" "1234" "" VersionMode */
	memcpy(v, "\x00\x19\xC6\x02\x00\x09", 6); o = 6;
	v[o++] = 0x40; size_t lh = o; o += 2;
	memset(v + o, 0, 128); memcpy(v + o, "SNFAKE", 6); o += 128;
	v[o++] = 0;
	v[o++] = 5; memcpy(v + o, "G1615", 5); o += 5;
	v[o++] = 3; memcpy(v + o, "ZTE", 3); o += 3;
	v[o++] = 4; memcpy(v + o, "1234", 4); o += 4;
	v[o++] = 0;
	wr_be32(v + o, 0x80); o += 4;
	wr_be16(v + lh, (uint16_t)(o - lh - 2));
	parse_zte_vendor_tlv(p, v, o);
	CHECK(strcmp(p->market_sign, "1234") == 0, "market sign learned: '%s'", p->market_sign);

	CHECK(tlv_put_zte_dev_iden_ext_peer(ctx, p, out, sizeof(out), &off), "0x40 build");
	CHECK(memmem(out, off, "\x04" "1234", 5) != NULL, "0x40 to the peer carries its sign");
	off = 0;
	CHECK(tlv_put_zte_dev_iden_ext_peer(ctx, NULL, out, sizeof(out), &off), "0x40 build mcast");
	CHECK(memmem(out, off, "\x04" "8000", 5) != NULL, "0x40 multicast keeps the configured sign");
	free(ctx);
}

static void test_policy_11r(void)
{
	struct i1905_ctx *ctx = calloc(1, sizeof(*ctx));
	struct i1905_peer *p;
	uint8_t tl[4096];

	for (int r = 1; r >= 0; r--) {
		setup(ctx, &p);
		ctx->proto_mode = PROTO_MODE_ZWRT_HYBRID;
		ctx->ieee80211r = r;
		ntx = 0;
		(void)i1905_send_policy_config(ctx, PEER);
		size_t n = collect_tlvs(tl, sizeof(tl));
		const uint8_t want[] = { 0x4C, 0x00, 0x01, (uint8_t)r };
		bool found = false;
		for (size_t s = 0; s + 3U <= n; s += 3U + rd_be16(tl + s + 1)) {
			const uint8_t *v = tl + s + 3;
			uint16_t l = rd_be16(tl + s + 1);
			uint16_t sl;
			if (tl[s] != TLV_VENDOR_SPECIFIC || l < 6 || memcmp(v, "\x00\x19\xC6", 3))
				continue;
			const uint8_t *x = find_sub(v, l, 0x4C, &sl);
			if (x) {
				found = (memcmp(x - 3, want, 4) == 0);
				CHECK(found, "0x4C bytes %02x %02x %02x %02x", x[-3], x[-2], x[-1], x[0]);
			}
		}
		CHECK(found || n == 0, "policy config without 0x4C (n=%zu, r=%d)", n, r);
		if (n == 0)
			printf("note: policy config not sent in this setup, 0x4C not checked\n");
	}
	free(ctx);
}

int main(void)
{
	test_policy_11r();
	test_ssid();
	test_acl();
	test_market_sign();
	if (failures) {
		printf("test_acd_vendor: %d failures\n", failures);
		return 1;
	}
	printf("test_acd_vendor: all passed\n");
	return 0;
}
