/* SPDX-License-Identifier: GPL-2.0-only */
#include <arpa/inet.h>
#include <errno.h>
#include <linux/if_ether.h>
#include <linux/if_packet.h>
#include <net/if.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

#include "zte_fttrd.h"

/* OMCI frame exchanged with the ZX279201 over the inner port, same layout as the
 * factory driver (fpp_convertDrvPkt2CpuPkt / fpp_convertCpuPkt2DrvPkt):
 * [0..5] DA | [6..11] SA | [12..13] 0x0701 | [14..15] gemport | [16..17] type |
 * [18..63] zero | [64..107] OMCI without its CRC
 *
 * The chip strips a fixed 64-byte header. A frame with the OMCI right after the
 * type field is dropped without any error counter moving. It also appends the
 * OMCI CRC downstream and checks it upstream (rsmcon_0 omci_crc_en0).
 */
struct zx201_omci_frame {
	uint8_t da[6];
	uint8_t sa[6];
	uint16_t tpid_be;
	uint16_t gem_be;
	uint16_t etype_be;
	uint8_t pad[46];
	uint16_t tc_id_be;
	uint8_t msg_type;
	uint8_t dev_id;
	uint16_t me_class_be;
	uint16_t me_inst_be;
	uint8_t content[32];
	uint32_t trailer_len_be;
} __attribute__((packed));

_Static_assert(sizeof(struct zx201_omci_frame) == 108, "OMCI frame layout");

int omci_olt_open(struct fttr_ctx *ctx)
{
	struct ifreq ifr;

	omci_olt_close(ctx);
	ctx->omci_sock = socket(AF_PACKET, SOCK_RAW | SOCK_NONBLOCK | SOCK_CLOEXEC,
				htons(ETH_P_ALL));
	if (ctx->omci_sock < 0)
		return -errno;

	memset(&ifr, 0, sizeof(ifr));
	snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "mini-olt");
	if (ioctl(ctx->omci_sock, SIOCGIFINDEX, &ifr) < 0) {
		omci_olt_close(ctx);
		return -ENODEV;
	}
	ctx->omci_ifindex = ifr.ifr_ifindex;

	if (ioctl(ctx->omci_sock, SIOCGIFHWADDR, &ifr) == 0)
		memcpy(ctx->host_mac, ifr.ifr_hwaddr.sa_data, 6);
	else {
		const uint8_t def_mac[6] = { 0x02, 0x00, 0x5a, 0x54, 0x45, 0x00 };
		memcpy(ctx->host_mac, def_mac, 6);
	}

	/* Ensure mini-olt netdev is UP so 0x0701 packets arrive */
	if (ioctl(ctx->omci_sock, SIOCGIFFLAGS, &ifr) == 0 && !(ifr.ifr_flags & IFF_UP)) {
		ifr.ifr_flags |= IFF_UP;
		(void)ioctl(ctx->omci_sock, SIOCSIFFLAGS, &ifr);
	}

	struct sockaddr_ll sll = {
		.sll_family = AF_PACKET,
		.sll_protocol = htons(ETH_P_ALL),
		.sll_ifindex = ctx->omci_ifindex,
	};
	if (bind(ctx->omci_sock, (struct sockaddr *)&sll, sizeof(sll)) < 0) {
		int err = -errno;
		omci_olt_close(ctx);
		return err;
	}
	return 0;
}

static int omci_send_pdu(struct fttr_ctx *ctx, uint16_t gem, uint8_t msg_type,
			 uint16_t me_class, uint16_t me_inst,
			 const uint8_t content[32])
{
	struct zx201_omci_frame f;
	static const uint8_t peer_mac[6] = { 0x02, 0x00, 0x5a, 0x54, 0x45, 0x01 };

	if (ctx->omci_sock < 0)
		return -EBADF;

	memset(&f, 0, sizeof(f));
	memcpy(f.da, peer_mac, 6);
	memcpy(f.sa, ctx->host_mac, 6);
	f.tpid_be = htons(0x0701U);
	f.gem_be = htons(gem);
	f.etype_be = htons(0x88b5U);
	f.tc_id_be = htons(++ctx->omci_tid_seq | 0x8000U);
	f.msg_type = msg_type; /* AR=1 | action */
	f.dev_id = 0x0aU;      /* ITU-T G.988 Baseline OMCI */
	f.me_class_be = htons(me_class);
	f.me_inst_be = htons(me_inst);
	if (content)
		memcpy(f.content, content, 32);
	f.trailer_len_be = htonl(0x00000028U);

	return send(ctx->omci_sock, &f, sizeof(f), 0) < 0 ? -errno : 0;
}

/* Baseline OMCI is stop-and-wait: one request per ONU is in flight and a lost
 * one is repeated with the same transaction ID. Sending the whole set blindly
 * works only with an ONU that answers within a few milliseconds.
 */
#define OMCI_ACT_CREATE		0x44U
#define OMCI_ACT_DELETE		0x46U
#define OMCI_ACT_SET		0x48U
#define OMCI_ACT_GET		0x49U
#define OMCI_ACT_MIB_UPLOAD	0x4dU
#define OMCI_ACT_MIB_UPLOAD_NEXT 0x4eU
#define OMCI_ACT_MIB_RESET	0x4fU
#define OMCI_TIMEOUT_MS		1000
#define OMCI_TIMEOUT_SLOW_MS	3000	/* MIB reset, and the upload snapshot */
#define OMCI_RESENDS		3U
#define OMCI_MAX_UPLOAD		4096U

#define OMCI_BRIDGE		1U	/* ME 45 */
#define OMCI_DEF_TCONT		0x8001U
#define OMCI_BP_ANI		0x0101U	/* ME 47 instances, freely chosen by the OLT */
#define OMCI_BP_UNI		0x2101U
#define OMCI_BP_VEIP		0xa101U
#define OMCI_BP_MGMT		0x4101U	/* IP host bridge port, also its ME 84 */

enum omci_prov_phase {
	OMCI_PROV_IDLE = 0,
	OMCI_PROV_RESET,
	OMCI_PROV_UPLOAD,
	OMCI_PROV_UPLOAD_NEXT,
	OMCI_PROV_CONFIG,
	/* LOID authentication, ahead of the MIB reset (non-legacy modes only) */
	OMCI_PROV_OLTG,		/* OLT-G first: a ZWRT slave then reports its FTTR LOID */
	OMCI_PROV_AUTH_LOID,
	OMCI_PROV_AUTH_PW,
	OMCI_PROV_AUTH_SET,
	OMCI_PROV_AUTH_REVOKE,	/* status 1 went unacknowledged: take it back */
};

struct omci_req {
	uint8_t type;
	uint16_t me_class;
	uint16_t me_inst;
	uint8_t c[32];
	bool must;	/* the slave carries no traffic without it */
	bool mgmt;	/* management VLAN step: a timeout skips it */
};

static void put16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)(v >> 8);
	p[1] = (uint8_t)v;
}

static uint16_t get16(const uint8_t *p)
{
	return (uint16_t)((uint16_t)p[0] << 8 | p[1]);
}

/* MAC bridge port (ME 47) with the factory OLT's defaults */
static void omci_bridge_port(struct omci_req *r, uint16_t inst, uint8_t port,
			     uint8_t tp_type, uint16_t tp_ptr)
{
	r->me_class = 47U;
	r->me_inst = inst;
	put16(&r->c[0], OMCI_BRIDGE);
	r->c[2] = port;
	r->c[3] = tp_type;
	put16(&r->c[4], tp_ptr);
	put16(&r->c[8], 1U);	/* path cost */
	r->c[10] = 1U;		/* spanning tree */
	r->c[11] = 1U;		/* LLC encapsulation */
}

/* OLT-G: the equipment ID lets a ZWRT slave recognise a ZWRT master. The
 * vendor stays the one a factory slave expects.
 */
static void omci_oltg_req(struct omci_req *r)
{
	r->type = OMCI_ACT_SET;
	r->me_class = 131U;
	r->me_inst = 0U;
	r->c[0] = 0xc0U; /* vendor ID, equipment ID */
	memcpy(&r->c[2], "ZTEG", 4);
	memset(&r->c[6], ' ', 20);
	memcpy(&r->c[6], FTTR_OLT_EQUIPMENT_ID, sizeof(FTTR_OLT_EQUIPMENT_ID) - 1U);
}

/* Request number "step" of the service model the factory master builds for its
 * slaves: one transparent MAC bridge that joins every LAN port, the VEIP and
 * the GEM ports. There is no VLAN filter, so tagged frames pass as they are.
 * With the management VLAN on, the slave's IP host joins the bridge on its own
 * port, which alone carries a VLAN filter (the management VID). The UNI, VEIP
 * and ANI ports keep no filter and there is no ME 171: a ZWRT slave would turn
 * those into flows that take the user LAN's untagged and tagged traffic.
 * Returns false past the last step.
 */
static bool omci_cfg_step(const struct fttr_onu *onu, unsigned int step,
			  struct omci_req *r)
{
	/* Downstream-only GEMs shared by all ONUs, as used by fttr0 in the kernel:
	 * 0x0ffe carries broadcast and unknown unicast, 0x0ffd multicast.
	 */
	static const uint16_t shared_gem[] = { 0x0ffeU, 0x0ffdU };
	unsigned int n = 0;

	memset(r, 0, sizeof(*r));
	r->type = OMCI_ACT_CREATE;

	if (step == n++) {
		omci_oltg_req(r);
		return true;
	}

	/* An authenticated ONU whose MIB reset cleared the status hears it again */
	if (onu->auth_state == FTTR_AUTH_OK && onu->auth_me != FTTR_LOID_ME_AUTO &&
	    step == n++) {
		r->type = OMCI_ACT_SET;
		r->me_class = fttr_loid_me_class(onu->auth_me);
		put16(&r->c[0], (uint16_t)(fttr_loid_mask(onu->auth_me) >> 2));
		r->c[2] = 1U;
		return true;
	}

	/* MAC bridge service profile. Unknown MACs must be flooded, not dropped */
	if (step == n++) {
		r->me_class = 45U;
		r->me_inst = OMCI_BRIDGE;
		r->c[0] = 1U; /* spanning tree */
		r->c[1] = 1U; /* learning */
		r->c[2] = 1U; /* LAN port to LAN port */
		put16(&r->c[3], 0xffffU); /* priority: never the root */
		put16(&r->c[5], 15U * 256U); /* max age, 1/256 s */
		put16(&r->c[7], 5U * 256U);  /* hello */
		put16(&r->c[9], 15U * 256U); /* forward delay */
		put16(&r->c[15], 300U); /* ageing, low half of 4 bytes */
		return true;
	}

	for (uint8_t i = 0; i < onu->omci_uni_cnt; i++) {
		if (step == n++) {
			omci_bridge_port(r, (uint16_t)(OMCI_BP_UNI + i), (uint8_t)(i + 1U),
					 1U, onu->omci_uni[i]);
			return true;
		}
		if (step == n++) {
			r->type = OMCI_ACT_SET; /* PPTP Ethernet UNI: unlock */
			r->me_class = 11U;
			r->me_inst = onu->omci_uni[i];
			r->c[0] = 0x08U;
			return true;
		}
	}
	if (onu->omci_has_veip) {
		if (step == n++) {
			omci_bridge_port(r, OMCI_BP_VEIP, 0x20U, 11U, onu->omci_veip);
			return true;
		}
		if (step == n++) {
			r->type = OMCI_ACT_SET; /* VEIP: unlock */
			r->me_class = 329U;
			r->me_inst = onu->omci_veip;
			r->c[0] = 0x80U;
			return true;
		}
	}

	/* T-CONT: Alloc-ID = 0x100 + onu_id */
	if (step == n++) {
		r->type = OMCI_ACT_SET;
		r->me_class = 262U;
		r->me_inst = onu->omci_tcont;
		r->c[0] = 0x80U;
		put16(&r->c[2], onu->alloc_id);
		r->must = true;
		return true;
	}

	/* GAL Ethernet profile: 1600-byte payload, the factory value */
	if (step == n++) {
		r->me_class = 272U;
		r->me_inst = OMCI_BRIDGE;
		put16(&r->c[0], 1600U);
		return true;
	}

	/* Unicast service: GEM port CTP -> interworking TP -> bridge port */
	if (step == n++) {
		r->me_class = 268U;
		r->me_inst = onu->data_gem;
		put16(&r->c[0], onu->data_gem);
		put16(&r->c[2], onu->omci_tcont);
		r->c[4] = 3U; /* bidirectional */
		put16(&r->c[5], onu->omci_us_queue);
		put16(&r->c[9], onu->omci_ds_queue);
		r->must = true;
		return true;
	}
	if (step == n++) {
		r->me_class = 266U;
		r->me_inst = onu->data_gem;
		put16(&r->c[0], onu->data_gem);
		r->c[2] = 1U; /* MAC-bridged LAN */
		put16(&r->c[3], OMCI_BRIDGE);
		put16(&r->c[7], OMCI_BRIDGE);
		r->must = true;
		return true;
	}
	if (step == n++) {
		omci_bridge_port(r, OMCI_BP_ANI, 0x40U, 5U, onu->data_gem);
		return true;
	}

	/* Shared GEMs with their multicast interworking TPs. Without them the
	 * slave drops every ARP, DHCP and IPv6 ND frame the master broadcasts.
	 */
	for (unsigned int i = 0; i < sizeof(shared_gem) / sizeof(shared_gem[0]); i++) {
		if (step == n++) {
			r->me_class = 268U;
			r->me_inst = shared_gem[i];
			put16(&r->c[0], shared_gem[i]);
			r->c[4] = 2U; /* ANI-to-UNI, no T-CONT */
			put16(&r->c[9], onu->omci_ds_queue);
			r->must = true;
			return true;
		}
		if (step == n++) {
			r->me_class = 281U;
			r->me_inst = shared_gem[i];
			put16(&r->c[0], shared_gem[i]);
			r->c[2] = 1U;
			put16(&r->c[3], OMCI_BRIDGE);
			put16(&r->c[7], OMCI_BRIDGE);
			r->must = true;
			return true;
		}
		if (step == n++) {
			omci_bridge_port(r, (uint16_t)(OMCI_BP_ANI + 1U + i),
					 (uint8_t)(0x41U + i), 6U, shared_gem[i]);
			return true;
		}
	}

	/* Management VLAN. None of it is needed for user traffic. The IP host
	 * is switched on last, and only once its port and VLAN filter exist:
	 * otherwise it would sit on the user bridge without a filter.
	 */
	if (!onu->omci_mgmt_vid || !onu->omci_has_iphost)
		return false;
	r->mgmt = true;
	if (step == n++) {
		omci_bridge_port(r, OMCI_BP_MGMT, 0x30U, 4U, onu->omci_iphost);
		return true;
	}
	if (step == n++) {
		/* VLAN tagging filter data: VID list, forward operation, entries */
		r->me_class = 84U;
		r->me_inst = OMCI_BP_MGMT;
		put16(&r->c[0], onu->omci_mgmt_vid); /* TCI: priority 0, CFI 0 */
		r->c[24] = 0x10U; /* positive VID filter, untagged discarded */
		r->c[25] = 1U;
		return true;
	}
	if (step == n++) {
		if (onu->omci_mgmt_ok) {
			r->type = OMCI_ACT_SET; /* IP host config data: IP options */
			r->me_class = 134U;
			r->me_inst = onu->omci_iphost;
			r->c[0] = 0x80U;
			r->c[2] = 0x0bU; /* enable IP stack, respond to ping, DHCP */
		} else {
			/* Port or filter refused or unanswered: take the port away */
			r->type = OMCI_ACT_DELETE;
			r->me_class = 47U;
			r->me_inst = OMCI_BP_MGMT;
		}
		return true;
	}
	return false;
}

/* Request for the current phase; false when provisioning is complete */
static bool omci_prov_req(const struct fttr_onu *onu, struct omci_req *r)
{
	memset(r, 0, sizeof(*r));
	r->me_class = 2U; /* ONU data */
	switch (onu->prov_phase) {
	case OMCI_PROV_RESET:
		r->type = OMCI_ACT_MIB_RESET;
		return true;
	case OMCI_PROV_UPLOAD:
		r->type = OMCI_ACT_MIB_UPLOAD;
		return true;
	case OMCI_PROV_UPLOAD_NEXT:
		r->type = OMCI_ACT_MIB_UPLOAD_NEXT;
		put16(&r->c[0], onu->prov_step);
		return true;
	case OMCI_PROV_CONFIG:
		return omci_cfg_step(onu, onu->prov_step, r);
	case OMCI_PROV_OLTG:
		omci_oltg_req(r);
		return true;
	case OMCI_PROV_AUTH_LOID:
		r->type = OMCI_ACT_GET;
		r->me_class = fttr_loid_me_class(onu->auth_try_me);
		put16(&r->c[0], fttr_loid_mask(onu->auth_try_me));
		return true;
	case OMCI_PROV_AUTH_PW:
		r->type = OMCI_ACT_GET;
		r->me_class = fttr_loid_me_class(onu->auth_me);
		put16(&r->c[0], (uint16_t)(fttr_loid_mask(onu->auth_me) >> 1));
		return true;
	case OMCI_PROV_AUTH_SET:
	case OMCI_PROV_AUTH_REVOKE:
		r->type = OMCI_ACT_SET;
		r->me_class = fttr_loid_me_class(onu->auth_me);
		put16(&r->c[0], (uint16_t)(fttr_loid_mask(onu->auth_me) >> 2));
		r->c[2] = onu->prov_phase == OMCI_PROV_AUTH_REVOKE ? 2U : onu->auth_set_val;
		return true;
	default:
		return false;
	}
}

static void omci_prov_send(struct fttr_ctx *ctx, struct fttr_onu *onu, bool resend)
{
	struct omci_req r;
	uint16_t seq = ctx->omci_tid_seq;

	if (!omci_prov_req(onu, &r)) {
		bool ok = onu->prov_phase == OMCI_PROV_CONFIG && !onu->prov_failed;

		onu->prov_phase = OMCI_PROV_IDLE;
		if (ok && onu->state == ONU_STATE_O5_OPERATION) {
			onu->state = ONU_STATE_OMCI_SYNCED;
			fprintf(stderr, "zte-fttrd: onu=%u SN=%s provisioned over OMCI (uni=%u veip=%d tcont=0x%x)\n",
				onu->onu_id, onu->sn, onu->omci_uni_cnt,
				onu->omci_has_veip, onu->omci_tcont);
		}
		return;
	}

	if (resend) {
		/* Same transaction ID, so a slow ONU cannot answer twice */
		ctx->omci_tid_seq = (uint16_t)(onu->prov_tid - 1U);
		(void)omci_send_pdu(ctx, onu->omci_gem, r.type, r.me_class, r.me_inst, r.c);
		ctx->omci_tid_seq = seq;
	} else {
		(void)omci_send_pdu(ctx, onu->omci_gem, r.type, r.me_class, r.me_inst, r.c);
		onu->prov_tid = (uint16_t)(ctx->omci_tid_seq | 0x8000U);
		onu->prov_resends = 0U;
	}
	onu->prov_sent_ms = fttr_mono_ms();
	onu->provision_mono = fttr_mono_sec();
}

static void omci_prov_enter(struct fttr_ctx *ctx, struct fttr_onu *onu, uint8_t phase)
{
	if (phase == OMCI_PROV_CONFIG && onu->omci_mgmt_vid && !onu->omci_has_iphost &&
	    !onu->omci_iphost_warned) {
		onu->omci_iphost_warned = true;
		fprintf(stderr, "zte-fttrd: onu=%u SN=%s reports no IP host (ME 134): no management VLAN\n",
			onu->onu_id, onu->sn);
	}
	if (phase == OMCI_PROV_CONFIG)
		onu->omci_mgmt_ok = true;
	onu->prov_phase = phase;
	onu->prov_step = 0U;
	omci_prov_send(ctx, onu, false);
}

int omci_olt_provision_onu(struct fttr_ctx *ctx, struct fttr_onu *onu)
{
	/* The service model is configured only once the slave may carry it */
	if (!fttr_onu_service_open(ctx, onu))
		return -EPERM;
	if (onu->prov_tries < 255U)
		onu->prov_tries++;
	onu->prov_failed = false;
	onu->mib_counts = false;
	onu->telemetry_turn = 0U;
	onu->omci_uni_cnt = 0U;
	onu->omci_has_veip = false;
	onu->omci_has_iphost = false;
	/* Fixed for the whole run, so every step and its reply agree */
	onu->omci_mgmt_vid = ctx->cfg.mgmt_enabled ? ctx->cfg.mgmt_vid : 0U;
	onu->omci_tcont = OMCI_DEF_TCONT;
	onu->omci_tcont_seen = false;
	onu->omci_us_queue = 0U;
	onu->omci_ds_queue = 0U;

	onu->uni_count = FTTR_MAX_UNIS;
	for (int p = 0; p < FTTR_MAX_UNIS; p++) {
		onu->unis[p].link_up = (p == 0);
		onu->unis[p].speed_mbps = (p == 0) ? 2500U : 1000U;
		onu->unis[p].vlan_id = (p == 3 && ctx->cfg.iptv_vlan > 0) ?
				       ctx->cfg.iptv_vlan : 0U;
	}
	omci_prov_enter(ctx, onu, OMCI_PROV_RESET);
	return 0;
}

/* Note what the slave consists of. Instances come from its own MIB because
 * they differ between products.
 */
static void omci_prov_learn(struct fttr_onu *onu, const uint8_t c[32])
{
	uint16_t me_class = get16(&c[0]);
	uint16_t inst = get16(&c[2]);
	uint16_t mask = get16(&c[4]);

	switch (me_class) {
	case 11U: /* PPTP Ethernet UNI */
		for (uint8_t i = 0; i < onu->omci_uni_cnt; i++)
			if (onu->omci_uni[i] == inst)
				return;
		if (onu->omci_uni_cnt < FTTR_OMCI_MAX_UNIS)
			onu->omci_uni[onu->omci_uni_cnt++] = inst;
		break;
	case 329U: /* VEIP */
		if (!onu->omci_has_veip || inst < onu->omci_veip)
			onu->omci_veip = inst;
		onu->omci_has_veip = true;
		break;
	case 134U: /* IP host config data; a ZWRT slave has instance 1 */
		if (!onu->omci_has_iphost || inst < onu->omci_iphost)
			onu->omci_iphost = inst;
		onu->omci_has_iphost = true;
		onu->omci_iphost_warned = false;
		break;
	case 262U: /* T-CONT */
		if (!onu->omci_tcont_seen || inst < onu->omci_tcont)
			onu->omci_tcont = inst;
		onu->omci_tcont_seen = true;
		break;
	case 277U: { /* priority queue: attributes 1-5 precede the related port */
		static const uint8_t len[5] = { 1U, 2U, 2U, 2U, 2U };
		size_t off = 6U;

		if (!(inst & 0x8000U)) {
			if (!onu->omci_ds_queue)
				onu->omci_ds_queue = inst;
			break;
		}
		if (!(mask & 0x0400U))
			break;
		for (unsigned int a = 0; a < 5U; a++)
			if (mask & (0x8000U >> a))
				off += len[a];
		/* Queue of the lowest T-CONT, whatever order the slave uploads in */
		if (!onu->omci_us_queue || get16(&c[off]) < onu->omci_usq_tcont) {
			onu->omci_us_queue = inst;
			onu->omci_usq_tcont = get16(&c[off]);
		}
		break;
	}
	default:
		break;
	}
}

/*
 * LOID authentication. Until it succeeds the slave has its OMCC and nothing
 * else: no data grant, T-CONT or GEM, no service model, no fttr0 mask bit.
 */
static void omci_auth_finish(struct fttr_ctx *ctx, struct fttr_onu *onu,
			     bool ok, uint8_t status)
{
	onu->prov_phase = OMCI_PROV_IDLE;
	onu->auth_status = status;
	if (ok) {
		onu->auth_state = FTTR_AUTH_OK;
		onu->auth_backoff = ctx->cfg.loid_retry_sec;
		fprintf(stderr, "zte-fttrd: onu=%u SN=%s LOID \"%s\" accepted (ME %s)\n",
			onu->onu_id, onu->sn, onu->loid, fttr_loid_me_name(onu->auth_me));
		zx201_olt_open_service(ctx, onu);
		onu->prov_tries = 0U;
		(void)omci_olt_provision_onu(ctx, onu);
		return;
	}

	/* Stays in O5 with the OMCC: deactivating it would only make it range
	 * again straight away.
	 */
	onu->auth_state = FTTR_AUTH_REJECTED;
	onu->auth_rejects++;
	onu->auth_retry_mono = fttr_mono_sec() + onu->auth_backoff;
	fprintf(stderr, "zte-fttrd: onu=%u SN=%s LOID \"%s\" refused: %s (status %u, ME %s), next try in %us\n",
		onu->onu_id, onu->sn, onu->loid, fttr_auth_status_name(status), status,
		fttr_loid_me_name(onu->auth_me), onu->auth_backoff);
	onu->auth_backoff = (uint16_t)(onu->auth_backoff * 2U);
	if (onu->auth_backoff > FTTR_LOID_RETRY_MAX || onu->auth_backoff < FTTR_LOID_RETRY_MIN)
		onu->auth_backoff = FTTR_LOID_RETRY_MAX;
}

/* Another slave already carries traffic under this LOID */
static bool omci_auth_duplicate(const struct fttr_ctx *ctx, const struct fttr_onu *onu)
{
	for (int i = 0; i < FTTR_MAX_ONUS; i++) {
		const struct fttr_onu *o = &ctx->onus[i];

		if (o == onu || o->auth_state != FTTR_AUTH_OK || o->auth_status != 1U ||
		    !o->auth_loid_ok || !fttr_onu_service_open(ctx, o) ||
		    strcmp(o->sn, onu->sn) == 0)
			continue;
		if (!memcmp(o->auth_loid, onu->auth_loid, FTTR_LOID_LEN))
			return true;
	}
	return false;
}

static void omci_auth_decide(struct fttr_ctx *ctx, struct fttr_onu *onu)
{
	onu->auth_set_val = fttr_loid_decide(&ctx->cfg, onu->auth_loid, onu->auth_loid_ok,
					     onu->auth_pw_ok,
					     ctx->cfg.loid_dup_check &&
					     omci_auth_duplicate(ctx, onu));
	if (!onu->auth_set_val) {
		omci_auth_finish(ctx, onu, false, 0U);
		return;
	}
	omci_prov_enter(ctx, onu, OMCI_PROV_AUTH_SET);
}

/* No usable LOID on this ME: ask the other one, or give up */
static void omci_auth_next_me(struct fttr_ctx *ctx, struct fttr_onu *onu)
{
	if (ctx->cfg.loid_me == FTTR_LOID_ME_AUTO && onu->auth_try_me == FTTR_LOID_ME_CTC) {
		onu->auth_try_me = FTTR_LOID_ME_ITU;
		omci_prov_enter(ctx, onu, OMCI_PROV_AUTH_LOID);
		return;
	}
	/* Only an ONU that plainly has neither ME passes without a LOID; a
	 * timeout or a garbled answer is no proof of that.
	 */
	onu->auth_me = FTTR_LOID_ME_AUTO;
	omci_auth_finish(ctx, onu, ctx->cfg.loid_mode == FTTR_LOID_ANY &&
			 ctx->cfg.loid_me == FTTR_LOID_ME_AUTO && onu->auth_unsupp >= 2U, 0U);
}

/* strict: the response has exactly AK and the action, no DB bit */
static void omci_auth_reply(struct fttr_ctx *ctx, struct fttr_onu *onu,
			    const uint8_t c[32], bool strict)
{
	uint8_t buf[FTTR_LOID_LEN];
	int rc;

	switch (onu->prov_phase) {
	case OMCI_PROV_OLTG:
		/* Only a ZWRT slave cares; a refusal does not stop the check */
		if (c[0] != 0U)
			fprintf(stderr, "zte-fttrd: onu=%u OLT-G set result %u\n",
				onu->onu_id, c[0]);
		omci_prov_enter(ctx, onu, OMCI_PROV_AUTH_LOID);
		return;
	case OMCI_PROV_AUTH_LOID:
		rc = strict ? fttr_loid_parse_get(c, fttr_loid_mask(onu->auth_try_me),
						  buf, FTTR_LOID_LEN) : -1;
		if (rc <= 0) {
			if (rc == 0)
				onu->auth_unsupp++;
			omci_auth_next_me(ctx, onu);
			return;
		}
		/* From here on everything goes to this ME, refusals included */
		onu->auth_me = onu->auth_try_me;
		memcpy(onu->auth_loid, buf, FTTR_LOID_LEN);
		onu->auth_loid_ok = fttr_loid_check(buf, onu->loid);
		if (ctx->cfg.loid_mode == FTTR_LOID_PW) {
			omci_prov_enter(ctx, onu, OMCI_PROV_AUTH_PW);
			return;
		}
		omci_auth_decide(ctx, onu);
		return;
	case OMCI_PROV_AUTH_PW:
		rc = strict ? fttr_loid_parse_get(c, (uint16_t)(fttr_loid_mask(onu->auth_me) >> 1),
						  buf, FTTR_LOID_PW_LEN) : -1;
		onu->auth_pw_ok = rc == 1 && fttr_loid_pw_equal(buf, ctx->cfg.loid_pw);
		fttr_secure_zero(buf, sizeof(buf));
		omci_auth_decide(ctx, onu);
		return;
	case OMCI_PROV_AUTH_SET:
		if (strict && fttr_loid_parse_set(c)) {
			omci_auth_finish(ctx, onu, onu->auth_set_val == 1U, onu->auth_set_val);
			return;
		}
		if (onu->auth_set_val == 1U) {
			/* It may have taken the success before refusing to say so */
			omci_prov_enter(ctx, onu, OMCI_PROV_AUTH_REVOKE);
			return;
		}
		omci_auth_finish(ctx, onu, false, onu->auth_set_val);
		return;
	case OMCI_PROV_AUTH_REVOKE:
		omci_auth_finish(ctx, onu, false, strict && fttr_loid_parse_set(c) ? 2U : 0U);
		return;
	default:
		return;
	}
}

/* The request of the current phase went unanswered three times */
static void omci_auth_timeout(struct fttr_ctx *ctx, struct fttr_onu *onu)
{
	fprintf(stderr, "zte-fttrd: onu=%u SN=%s no answer to LOID authentication (phase %u)\n",
		onu->onu_id, onu->sn, onu->prov_phase);
	switch (onu->prov_phase) {
	case OMCI_PROV_AUTH_LOID:
		omci_auth_next_me(ctx, onu);
		return;
	case OMCI_PROV_AUTH_PW:
		onu->auth_pw_ok = false;
		omci_auth_decide(ctx, onu);
		return;
	case OMCI_PROV_AUTH_SET:
		if (onu->auth_set_val == 1U) {
			omci_prov_enter(ctx, onu, OMCI_PROV_AUTH_REVOKE);
			return;
		}
		omci_auth_finish(ctx, onu, false, onu->auth_set_val);
		return;
	default:
		/* OLT-G unanswered: the OMCC is not up, try again later */
		omci_auth_finish(ctx, onu, false, 0U);
		return;
	}
}

/* Start (or repeat) the LOID check of a slave in O5 */
void omci_olt_auth_start(struct fttr_ctx *ctx, struct fttr_onu *onu)
{
	if (ctx->cfg.loid_mode == FTTR_LOID_LEGACY || onu->auth_state == FTTR_AUTH_OK ||
	    onu->prov_phase != OMCI_PROV_IDLE)
		return;
	onu->auth_state = FTTR_AUTH_PENDING;
	onu->auth_status = 0U;
	onu->auth_me = FTTR_LOID_ME_AUTO;
	onu->auth_unsupp = 0U;
	onu->auth_set_val = 0U;
	onu->auth_loid_ok = false;
	onu->auth_pw_ok = false;
	memset(onu->auth_loid, 0, sizeof(onu->auth_loid));
	memset(onu->loid, 0, sizeof(onu->loid));
	if (!onu->auth_backoff)
		onu->auth_backoff = ctx->cfg.loid_retry_sec;
	if (ctx->cfg.loid_invalid) {
		/* Nothing can be decided: keep it on the OMCC and say so */
		onu->auth_retry_mono = fttr_mono_sec() + FTTR_LOID_RETRY_MAX;
		fprintf(stderr, "zte-fttrd: onu=%u SN=%s held on the OMCC: the LOID settings are invalid\n",
			onu->onu_id, onu->sn);
		return;
	}
	if (onu->auth_attempts < UINT32_MAX)
		onu->auth_attempts++;
	onu->auth_try_me = ctx->cfg.loid_me == FTTR_LOID_ME_ITU ? FTTR_LOID_ME_ITU :
			   FTTR_LOID_ME_CTC;
	omci_prov_enter(ctx, onu, OMCI_PROV_OLTG);
}

static void omci_prov_reply(struct fttr_ctx *ctx, struct fttr_onu *onu,
			    const struct zx201_omci_frame *f)
{
	struct omci_req r;

	if (onu->prov_phase == OMCI_PROV_IDLE || ntohs(f->tc_id_be) != onu->prov_tid ||
	    !omci_prov_req(onu, &r) || ((f->msg_type ^ r.type) & 0x1fU) != 0U ||
	    ntohs(f->me_class_be) != r.me_class || ntohs(f->me_inst_be) != r.me_inst)
		return;

	if (onu->prov_phase >= OMCI_PROV_OLTG) {
		omci_auth_reply(ctx, onu, f->content, f->msg_type == (0x20U | (r.type & 0x1fU)));
		return;
	}

	switch (onu->prov_phase) {
	case OMCI_PROV_RESET:
		if (f->content[0] != 0U)
			fprintf(stderr, "zte-fttrd: onu=%u MIB reset result %u\n",
				onu->onu_id, f->content[0]);
		omci_prov_enter(ctx, onu, OMCI_PROV_UPLOAD);
		return;
	case OMCI_PROV_UPLOAD:
		onu->prov_total = get16(&f->content[0]);
		if (onu->prov_total > OMCI_MAX_UPLOAD)
			onu->prov_total = OMCI_MAX_UPLOAD;
		omci_prov_enter(ctx, onu, onu->prov_total ? OMCI_PROV_UPLOAD_NEXT :
							    OMCI_PROV_CONFIG);
		return;
	case OMCI_PROV_UPLOAD_NEXT:
		omci_prov_learn(onu, f->content);
		if (onu->prov_step + 1U >= onu->prov_total) {
			omci_prov_enter(ctx, onu, OMCI_PROV_CONFIG);
			return;
		}
		break;
	default:
		/* 7 = the ME already existed */
		if (f->content[0] != 0U && f->content[0] != 7U) {
			fprintf(stderr, "zte-fttrd: onu=%u rejected ME %u inst 0x%x: result %u%s\n",
				onu->onu_id, r.me_class, r.me_inst, f->content[0],
				r.must ? "" : " (optional)");
			if (r.must)
				onu->prov_failed = true;
			if (r.mgmt && r.type == OMCI_ACT_CREATE)
				onu->omci_mgmt_ok = false;
		}
		break;
	}
	onu->prov_step++;
	omci_prov_send(ctx, onu, false);
}

bool omci_olt_provision_tick(struct fttr_ctx *ctx)
{
	int64_t now = fttr_mono_ms();
	bool pending = false;

	for (int i = 0; i < FTTR_MAX_ONUS; i++) {
		struct fttr_onu *o = &ctx->onus[i];
		struct omci_req r;
		/* OLT-G is the first request after O5, when the OMCC may lag */
		bool slow = o->prov_phase == OMCI_PROV_RESET ||
			    o->prov_phase == OMCI_PROV_UPLOAD ||
			    o->prov_phase == OMCI_PROV_OLTG;

		if (o->prov_phase == OMCI_PROV_IDLE)
			continue;
		if (!o->present || !o->online) {
			o->prov_phase = OMCI_PROV_IDLE;
			continue;
		}
		if (now - o->prov_sent_ms < (slow ? OMCI_TIMEOUT_SLOW_MS : OMCI_TIMEOUT_MS)) {
			pending = true;
			continue;
		}
		if (o->prov_resends < OMCI_RESENDS) {
			uint8_t sent = o->prov_resends;

			omci_prov_send(ctx, o, true);
			o->prov_resends = (uint8_t)(sent + 1U);
			pending = true;
			continue;
		}
		if (o->prov_phase >= OMCI_PROV_OLTG) {
			omci_auth_timeout(ctx, o);
			pending |= o->prov_phase != OMCI_PROV_IDLE;
			continue;
		}
		/* The upload only refines the model; go on with the defaults */
		if (o->prov_phase == OMCI_PROV_UPLOAD || o->prov_phase == OMCI_PROV_UPLOAD_NEXT) {
			fprintf(stderr, "zte-fttrd: onu=%u MIB upload stopped at %u/%u\n",
				o->onu_id, o->prov_step, o->prov_total);
			omci_prov_enter(ctx, o, OMCI_PROV_CONFIG);
			pending = true;
			continue;
		}
		/* A management VLAN step is optional: go on without it. A Create
		 * that may or may not have been applied keeps the IP host off.
		 */
		if (o->prov_phase == OMCI_PROV_CONFIG && omci_prov_req(o, &r) && r.mgmt) {
			fprintf(stderr, "zte-fttrd: onu=%u OMCI timeout on ME %u inst 0x%x (optional)\n",
				o->onu_id, r.me_class, r.me_inst);
			if (r.type == OMCI_ACT_CREATE)
				o->omci_mgmt_ok = false;
			o->prov_step++;
			omci_prov_send(ctx, o, false);
			pending |= o->prov_phase != OMCI_PROV_IDLE;
			continue;
		}
		fprintf(stderr, "zte-fttrd: onu=%u SN=%s OMCI timeout in phase %u step %u\n",
			o->onu_id, o->sn, o->prov_phase, o->prov_step);
		o->prov_phase = OMCI_PROV_IDLE;
	}
	return pending;
}

int omci_olt_poll_onu_telemetry(struct fttr_ctx *ctx, struct fttr_onu *onu)
{
	uint8_t c[32] = {0};
	uint8_t turn;

	if (onu->prov_phase != OMCI_PROV_IDLE)
		return -EAGAIN;

	/* One request at a time. ONU data (ME 2) reports the MIB data sync */
	turn = onu->telemetry_turn++;
	if (turn & 1U) {
		c[0] = 0x80U;
		return omci_send_pdu(ctx, onu->omci_gem, 0x49U, 2U, 0U, c);
	}
	if (turn % 32U == 0U) {
		/* ONT2-G equipment ID (ME 257, mask 0x4000) */
		c[0] = 0x40U;
		return omci_send_pdu(ctx, onu->omci_gem, 0x49U, 257U, 0U, c);
	}
	/* ANI-G optical signal level and transmit optical level: attributes 10
	 * and 14 of ME 263, mask 0x0044
	 */
	c[0] = 0x00U;
	c[1] = 0x44U;
	return omci_send_pdu(ctx, onu->omci_gem, 0x49U, 263U, 0x8001U, c);
}

/* The sync counter is 0 only in a MIB that nobody has configured: the ONU lost
 * its service model, for example because its OMCI stack restarted, while the
 * PLOAM state stayed O5.
 */
static void omci_audit(struct fttr_ctx *ctx, struct fttr_onu *onu, uint8_t sync)
{
	if (onu->prov_phase != OMCI_PROV_IDLE || onu->state != ONU_STATE_OMCI_SYNCED ||
	    !fttr_onu_service_open(ctx, onu))
		return;
	if (sync) {
		onu->mib_counts = true;
		return;
	}
	if (onu->mib_counts)
		onu->prov_tries = 0U;
	else if (onu->prov_tries >= FTTR_OMCI_MAX_TRIES)
		return; /* an ONU that never counts */
	fprintf(stderr, "zte-fttrd: onu=%u SN=%s lost its MIB, provisioning again\n",
		onu->onu_id, onu->sn);
	onu->state = ONU_STATE_O5_OPERATION;
	(void)omci_olt_provision_onu(ctx, onu);
}

void omci_olt_handle_rx(struct fttr_ctx *ctx)
{
	struct zx201_omci_frame f;
	int64_t mono_now = fttr_mono_sec();

	while (ctx->omci_sock >= 0) {
		ssize_t n = recv(ctx->omci_sock, &f, sizeof(f), 0);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			break;
		}
		/* Discard short non-OMCI frames (e.g. IPv6 RS/DAD on mini-olt)
		 * without prematurely breaking the socket drain loop.
		 */
		if ((size_t)n < sizeof(f))
			continue;
		/* The chip fills in DA, SA and type itself, so do not match them.
		 * AR or a clear AK would be our own request, not a response.
		 */
		if (ntohs(f.tpid_be) != 0x0701U || f.dev_id != 0x0aU ||
		    ntohl(f.trailer_len_be) != 0x00000028U ||
		    (f.msg_type & 0x60U) != 0x20U)
			continue;

		/* The ONU whose OMCC this is (Configure_Port-ID), not the slot
		 * the GEM number happens to index. Today omci_gem = onu_id, so
		 * a ZTE slave is found exactly as before.
		 */
		uint16_t gem = ntohs(f.gem_be);
		struct fttr_onu *o = NULL;

		for (int i = 0; i < FTTR_MAX_ONUS; i++) {
			if (ctx->onus[i].present && ctx->onus[i].omci_gem == gem) {
				o = &ctx->onus[i];
				break;
			}
		}
		if (!o)
			continue;
		o->last_seen_mono = mono_now;
		o->omci_rx_mono = mono_now;
		ctx->idle_ticks = 0;
		uint16_t me_class = ntohs(f.me_class_be);
		uint8_t action = f.msg_type & 0x1fU;

		if (action == 9U && me_class == 257U && f.content[0] == 0) {
			/* Parse clean ASCII EquipmentID (zero XSS / control chars) */
			char eq[21] = {0};
			for (int i = 0; i < 20; i++) {
				uint8_t ch = f.content[3 + i];
				eq[i] = (ch >= 0x20 && ch <= 0x7e) ? (char)ch : '\0';
			}
			if (eq[0])
				snprintf(o->model, sizeof(o->model), "%s", eq);
		} else if (action == 9U && me_class == 263U && f.content[0] == 0 &&
			   f.content[1] == 0x00U && f.content[2] == 0x44U) {
			/* ITU-T G.988 9.2.1 ANI-G: 2s complement in 0.002 dBm units */
			int16_t rx_raw = (int16_t)(((uint16_t)f.content[3] << 8) | f.content[4]);
			int16_t tx_raw = (int16_t)(((uint16_t)f.content[5] << 8) | f.content[6]);
			o->onu_rx_dbm = (double)rx_raw * 0.002;
			o->onu_tx_dbm = (double)tx_raw * 0.002;
		}

		omci_prov_reply(ctx, o, &f);
		if (action == 9U && me_class == 2U && f.content[0] == 0)
			omci_audit(ctx, o, f.content[3]);
	}
}

/* zte_fttr.mgmt changed: provision again every slave whose service model was
 * built (or is being built) with another management VLAN. The MIB reset
 * interrupts its traffic for a few seconds. A slave still in LOID
 * authentication picks the new settings up when it gets there.
 */
void omci_olt_mgmt_changed(struct fttr_ctx *ctx)
{
	uint16_t vid = ctx->cfg.mgmt_enabled ? ctx->cfg.mgmt_vid : 0U;

	for (int i = 0; i < FTTR_MAX_ONUS; i++) {
		struct fttr_onu *o = &ctx->onus[i];

		if (!o->present || !o->online || o->prov_phase >= OMCI_PROV_OLTG ||
		    !fttr_onu_service_open(ctx, o) || o->omci_mgmt_vid == vid)
			continue;
		if (o->prov_phase == OMCI_PROV_IDLE && o->state != ONU_STATE_OMCI_SYNCED)
			continue;
		/* Its MIB upload showed no IP host: nothing to add or take away */
		if (!o->omci_has_iphost && (o->prov_phase == OMCI_PROV_IDLE ||
					    o->prov_phase == OMCI_PROV_CONFIG))
			continue;
		fprintf(stderr, "zte-fttrd: onu=%u SN=%s management VLAN changed, provisioning again\n",
			o->onu_id, o->sn);
		o->state = ONU_STATE_O5_OPERATION;
		o->prov_tries = 0U;
		(void)omci_olt_provision_onu(ctx, o);
	}
}

void omci_olt_close(struct fttr_ctx *ctx)
{
	if (ctx->omci_sock >= 0) {
		close(ctx->omci_sock);
		ctx->omci_sock = -1;
	}
}
