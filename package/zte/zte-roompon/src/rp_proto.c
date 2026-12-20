// SPDX-License-Identifier: GPL-2.0-only
/*
 * RoomPON framing and payload helpers. No libubox here, so the unit test
 * builds on any host with zlib.
 */
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#include "rp_proto.h"

/* G1615 /bin/fttr name table 0x3f9e0 (same as AV5 0x2cb20 for 0..36). */
static const char *const rp_names[RP_EV_MAX] = {
	[0] = "ID_FTTR_CUSTOMIZE_START",
	[1] = "ID_FTTR_REPORT_SLAVE_BR0_ADDRESS",
	[2] = "ID_FTTR_REPORT_SLAVE_STA_INFO",
	[3] = "ID_FTTR_IPTVBIND_MASTER_TO_SLAVE",
	[4] = "ID_FTTR_WEBLOGINUSERPASS_MASTER_TO_SLAVE",
	[5] = "ID_FTTR_WANLEDSTATUS_MASTER_TO_SLAVE",
	[6] = "ID_FTTR_SLAVE_BR0_UP_SLAVE_TO_MASTER",
	[7] = "ID_FTTR_IPTV_BIND_SET_MASTER_TO_SLAVE",
	[8] = "ID_FTTR_SLAVE_OPTICAL_MASTER_TO_SLAVE",
	[9] = "ID_FTTR_WLAN_RADIO_SET_MASTER_TO_SLAVE",
	[10] = "ID_FTTR_WLAN_RADIO_GET_MASTER_TO_SLAVE",
	[11] = "ID_FTTR_WEB_MASTER_SYNCHRONIZE_SLAVE",
	[12] = "ID_FTTR_ZSCP_ALARM_SLAVE_TO_MASTER",
	[13] = "ID_FTTR_SEND_ROOMPON_MASTEROUI_ANDSN",
	[14] = "ID_FTTR_SEND_LINKINFO_MASTER_TO_SLAVE",
	[15] = "ID_FTTR_REPORT_STA_INFO_SLAVE_TO_MASTER",
	[16] = "ID_FTTR_ZSCP_OPERESP_S_TO_M",
	[17] = "ID_FTTR_ZSCP_OPEREQ_M_TO_S",
	[18] = "ID_FTTR_WLAN_SET_MASTER_TO_SLAVE",
	[19] = "ID_FTTR_PORT_VLAN_SET_M_TO_S",
	[20] = "ID_FTTR_PORT_VLAN_REPORT_S_TO_M",
	[21] = "ID_FTTR_DHCP_FILTER_SET_MASTER_TO_SLAVE",
	[22] = "ID_FTTR_SLAVE_BOSA_MASTER_TO_SLAVE",
	[23] = "ID_FTTR_PORT_ISOLATE_MASTER_TO_SLAVE",
	[30] = "ID_FTTR_MF_ALARM_S_TO_M",
	[31] = "ID_FTTR_MF_CMDREQ_M_TO_S",
	[32] = "ID_FTTR_MF_CMDRESP_S_TO_M",
	[33] = "ID_FTTR_MF_REPORT_S_TO_M",
	[34] = "ID_FTTR_REPORT_SLAVE_CAP",
	[35] = "ID_FTTR_MF_PERF_DATA_SLAVE_AND_MASTER",
	[36] = "ID_FTTR_SLAVE_TSERVER_MASTER_TO_SLAVE",
	[37] = "ID_FTTR_CUSTOMIZE_END",
};

/* G1615 own BinaryCmptlist, data 0x6963c: ids 1-23 and 30-35. */
const uint8_t rp_binary_cmpt_default[] = {
	1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20,
	21, 22, 23, 30, 31, 32, 33, 34, 35,
};
const size_t rp_binary_cmpt_default_len = sizeof(rp_binary_cmpt_default);

const char *rp_event_name(unsigned int id)
{
	return id < RP_EV_MAX ? rp_names[id] : NULL;
}

int rp_event_by_name(const char *name)
{
	const char *slash;
	unsigned int i;

	if (!name)
		return -1;
	slash = strchr(name, '/');
	if (slash)
		name = slash + 1;
	for (i = 0; i < RP_EV_MAX; i++)
		if (rp_names[i] && !strcmp(rp_names[i], name))
			return (int)i;
	return -1;
}

static uint32_t get_be32(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
	       ((uint32_t)p[2] << 8) | p[3];
}

static void put_be32(uint8_t *p, uint32_t v)
{
	p[0] = v >> 24;
	p[1] = v >> 16;
	p[2] = v >> 8;
	p[3] = v;
}

int rp_frame_parse(const uint8_t *buf, size_t len, size_t max_frame,
		   struct rp_frame *out)
{
	uint32_t flen;

	if (len < 4)
		return 0;
	flen = get_be32(buf);
	if (flen == 0 || flen > max_frame)
		return -1;
	if (len - 4 < flen)
		return 0;
	out->type = buf[4];
	out->flags = 0;
	out->payload = buf + 5;
	out->len = flen - 1;
	/*
	 * Stock PA_JSON_Sender_to_PlugC(compress=1) sends type 1 followed by a
	 * 0x00 compressed marker (from fttr_fill_compressed_json_buf) and the
	 * zlib stream. Valid JSON text never starts with NUL.
	 */
	if (out->type == RP_TYPE_JSON && out->len >= 1 && out->payload[0] == 0x00) {
		out->type = RP_TYPE_ZLIB;
		out->flags |= RP_FRAME_F_STOCK_ZLIB;
		out->payload++;
		out->len--;
	}
	return (int)(flen + 4);
}

size_t rp_stock_zlib_pad_len(size_t plain_len, size_t frame_wire_len)
{
	return plain_len + 5 > frame_wire_len ?
		(plain_len + 5) - frame_wire_len : 0;
}

void rp_frame_header(uint8_t hdr[5], uint8_t type, size_t plen)
{
	put_be32(hdr, (uint32_t)(plen + 1));
	hdr[4] = type;
}

char *rp_inflate(const uint8_t *in, size_t inlen, size_t max_out,
		 size_t *outlen)
{
	z_stream zs;
	size_t cap = 4096, used = 0;
	char *out, *n;
	int ret;

	if (!inlen || max_out < 2)
		return NULL;
	if (cap > max_out)
		cap = max_out;
	out = malloc(cap);
	if (!out)
		return NULL;
	memset(&zs, 0, sizeof(zs));
	if (inflateInit(&zs) != Z_OK) {
		free(out);
		return NULL;
	}
	zs.next_in = (Bytef *)in;
	zs.avail_in = (uInt)inlen;
	do {
		if (used == cap) {
			if (cap >= max_out)
				goto fail;
			cap = cap * 2 > max_out ? max_out : cap * 2;
			n = realloc(out, cap);
			if (!n)
				goto fail;
			out = n;
		}
		zs.next_out = (Bytef *)out + used;
		zs.avail_out = (uInt)(cap - used);
		ret = inflate(&zs, Z_NO_FLUSH);
		used = cap - zs.avail_out;
		if (ret != Z_OK && ret != Z_STREAM_END)
			goto fail;
		if (ret == Z_OK && zs.avail_in == 0 && zs.avail_out != 0)
			goto fail; /* truncated stream */
	} while (ret != Z_STREAM_END);
	inflateEnd(&zs);

	/* Stock compresses strlen + 1 bytes: drop the NUL, then terminate. */
	while (used && out[used - 1] == '\0')
		used--;
	if (used + 1 > cap) {
		n = realloc(out, used + 1);
		if (!n) {
			free(out);
			return NULL;
		}
		out = n;
	}
	out[used] = '\0';
	if (memchr(out, '\0', used)) {
		free(out);
		return NULL;
	}
	*outlen = used;
	return out;

fail:
	inflateEnd(&zs);
	free(out);
	return NULL;
}

uint8_t *rp_deflate(const char *str, size_t *outlen)
{
	uLong srclen = strlen(str) + 1;
	uLongf dlen = compressBound(srclen);
	uint8_t *out = malloc(dlen);

	if (!out)
		return NULL;
	if (compress2(out, &dlen, (const Bytef *)str, srclen, 9) != Z_OK) {
		free(out);
		return NULL;
	}
	*outlen = dlen;
	return out;
}

int rp_sevent_parse(const uint8_t *p, size_t len, struct rp_sevent *out)
{
	if (len < 10)
		return -1;
	memcpy(out->mac, p, 6);
	out->event = get_be32(p + 6);
	out->body = p + 10;
	out->len = len - 10;
	return 0;
}

uint8_t *rp_mevent_build(uint32_t event, const void *body, size_t blen,
			 uint16_t seq, size_t *outlen)
{
	uint8_t *out = malloc(4 + blen + 2);

	if (!out)
		return NULL;
	put_be32(out, event);
	if (blen)
		memcpy(out + 4, body, blen);
	out[4 + blen] = seq >> 8;
	out[4 + blen + 1] = seq & 0xff;
	*outlen = 4 + blen + 2;
	return out;
}

int rp_mevent_parse(const uint8_t *p, size_t len, uint32_t *event,
		    const uint8_t **body, size_t *blen, uint16_t *seq)
{
	if (len < 6)
		return -1;
	*event = get_be32(p);
	*body = p + 4;
	*blen = len - 6;
	*seq = (uint16_t)((p[len - 2] << 8) | p[len - 1]);
	return 0;
}

void rp_build_meshcfg(uint8_t out[RP_MESHCFG_LEN], int mesh_enable)
{
	static const char name[] = "OBJ_MESHCFG_ID";

	memset(out, 0, RP_MESHCFG_LEN);
	/* HIWORD(s[0]) = 1: name valid; s[6] = 0; name at s[7]. */
	out[2] = 1;
	memcpy(out + 28, name, sizeof(name) - 1);
	/*
	 * Bytes 64.. carry the master's 0x260-byte MultiAP config. The
	 * G1615 reads only byte 124 (enable) and applies it with
	 * CmMultiAPSetMultiAPCfg (0x205e4). The rest stays zero.
	 */
	out[RP_MESHCFG_ENABLE_OFF] = mesh_enable ? 1 : 0;
}

void rp_build_ouisn(uint8_t out[RP_OUISN_LEN], const char *oui, const char *sn)
{
	memset(out, 0, RP_OUISN_LEN);
	if (oui)
		strncpy((char *)out, oui, 8);
	if (sn)
		strncpy((char *)out + 9, sn, 64);
}

void rp_build_linkinfo(uint8_t out[RP_LINKINFO_LEN])
{
	memset(out, 0, RP_LINKINFO_LEN);
	memcpy(out, "1;", 2);
}

void rp_build_wanled(uint8_t out[4], int on)
{
	uint32_t v = on ? 1 : 0;

	out[0] = v & 0xff;
	out[1] = (v >> 8) & 0xff;
	out[2] = (v >> 16) & 0xff;
	out[3] = (v >> 24) & 0xff;
}

static int hexval(int c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	c = tolower(c);
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	return -1;
}

int rp_mac_parse(const char *s, uint8_t mac[6])
{
	int n = 0, hi, lo;

	if (!s)
		return -1;
	while (*s && n < 6) {
		if (*s == ':' || *s == '-') {
			s++;
			continue;
		}
		hi = hexval((unsigned char)s[0]);
		lo = s[1] ? hexval((unsigned char)s[1]) : -1;
		if (hi < 0 || lo < 0)
			return -1;
		mac[n++] = (uint8_t)(hi << 4 | lo);
		s += 2;
	}
	return (n == 6 && !*s) ? 0 : -1;
}

void rp_mac_fmt12(const uint8_t mac[6], char out[13])
{
	static const char hx[] = "0123456789ABCDEF";
	int i;

	for (i = 0; i < 6; i++) {
		out[i * 2] = hx[mac[i] >> 4];
		out[i * 2 + 1] = hx[mac[i] & 15];
	}
	out[12] = '\0';
}

void rp_mac_fmt17(const uint8_t mac[6], char out[18])
{
	static const char hx[] = "0123456789abcdef";
	int i;

	for (i = 0; i < 6; i++) {
		out[i * 3] = hx[mac[i] >> 4];
		out[i * 3 + 1] = hx[mac[i] & 15];
		out[i * 3 + 2] = i == 5 ? '\0' : ':';
	}
}

uint8_t *rp_hex_decode(const char *hex, size_t *outlen)
{
	size_t n = 0, cap = strlen(hex) / 2 + 1;
	uint8_t *out = malloc(cap);
	int hi, lo;

	if (!out)
		return NULL;
	while (*hex) {
		if (isspace((unsigned char)*hex) || *hex == ':') {
			hex++;
			continue;
		}
		hi = hexval((unsigned char)hex[0]);
		lo = hex[1] ? hexval((unsigned char)hex[1]) : -1;
		if (hi < 0 || lo < 0) {
			free(out);
			return NULL;
		}
		out[n++] = (uint8_t)(hi << 4 | lo);
		hex += 2;
	}
	*outlen = n;
	return out;
}

/*
 * Keys that may carry a Wi-Fi key, password or vendor secret in RoomPON/MF
 * JSON (SET_FU_WIFI_INFO "PWD", BR0 report "VrDat", login sync).
 */
static const char *const rp_secret_keys[] = {
	"\"PWD\"", "\"Password\"", "\"PassWord\"", "\"KeyPassphrase\"",
	"\"PreSharedKey\"", "\"WEPKey\"", "\"VrDat\"", "\"Key\"", NULL,
};

void rp_mask_secrets(char *json)
{
	const char *const *k;
	char *p, *q;

	for (k = rp_secret_keys; *k; k++) {
		p = json;
		while ((p = strstr(p, *k)) != NULL) {
			p += strlen(*k);
			while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')
				p++;
			if (*p != ':')
				continue;
			p++;
			while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')
				p++;
			if (*p != '"')
				continue;
			q = ++p;
			while (*q && *q != '"') {
				if (*q == '\\' && q[1])
					*q++ = '*';
				*q++ = '*';
			}
			p = q;
		}
	}
}

int rp_check_stock_image(const uint8_t *hdr, size_t len, const char *model)
{
	static const uint8_t magic[12] = {
		0x99, 0x99, 0x99, 0x99, 0x44, 0x44, 0x44, 0x44,
		0x55, 0x55, 0x55, 0x55,
	};
	char name[65];

	if (len < 0x240 || memcmp(hdr, magic, sizeof(magic)))
		return -1;
	/* Product string at 0x180, e.g. "ZXHN G1615 UNI V3.0.6P4N2". */
	memcpy(name, hdr + 0x180, 64);
	name[64] = '\0';
	if (strncmp(name, "ZXHN ", 5))
		return -1;
	if (model && *model && !strstr(name, model))
		return -2;
	return 0;
}
