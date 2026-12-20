// SPDX-License-Identifier: GPL-2.0-only
/*
 * zte-roompond: master side of RoomPON, the ZTE FTTR master/slave protocol
 * over IP, so that stock ZTE FTTR slaves (G1615 and family) behind a ZWRT
 * FTTR master register and can be managed as behind a stock ZTE master.
 *
 * Stock-derived (evidence in g1615-stock-slave-review.md):
 *  - TCP listener 23003 bound to the LAN bridge (AV5 lmCreateSocketListen,
 *    fttr_lm_mgr.c:202, SO_BINDTODEVICE "br0"); up to 18 sessions, the
 *    oldest closed first (LmTcpAcceptSession 0x189f8).
 *  - JSON Post handling and answers for ROOMPON_SLAVE_REPORT_CAP (0x142bc),
 *    ROOMPON_SLAVE_REPORT_BR0_ADDRESS (0x21dc0), ROOMPON_SLAVE_REPORT_STA_INFO
 *    (0x1a1c0).
 *  - Registration pushes after BR0_ADDRESS (FTTR_reg_event_deal_with 0x15d44):
 *    11 mesh config, 5 WAN LED, 13 master OUI+SN, 14 link info.
 *  - Master -> slave: one TCP connection to <BR0_Address>:23002 per message
 *    (fttr_connect_server 0x1df74, FTTR_Binary_Msg_Send 0x1f458).
 *  - Management: MF JSON in event 31, answers in event 32, upgrade result in
 *    event 33, alarms in event 30 (mf_mqtt RoomPon_Mqtt_Msg_Action_OneSlave
 *    0x55878, G1615 mf_slave_exec_cmd_req 0x29224).
 *  - Management, second channel: ZSCP JSON in event 17, answers in event 16
 *    (G1615 /bin/fttr zscp_slave_recv_cmd_req sub_29D60, op table off_6AE58;
 *    AV5 mqttd zscp_mqtt_msgrecv 0x64034 / zscp_exec_manage_oper_resp
 *    0x645c8). The G1615 cspd does not start mf_mqtt on region code 0, so MF
 *    goes unanswered there while ZSCP, handled inside fttr, still works.
 * Own design (marked where used): ubus API, periodic GET_SFU_INFO poll, the
 * one-shot HTTP server for SET_SFU_UPGRADE images, the image header guard,
 * the per-slave MF/ZSCP choice.
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <ifaddrs.h>
#include <inttypes.h>
#include <net/if.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <syslog.h>
#include <time.h>
#include <unistd.h>

#include <json-c/json.h>
#include <libubox/blobmsg.h>
#include <libubox/blobmsg_json.h>
#include <libubox/list.h>
#include <libubox/uloop.h>
#include <libubus.h>
#include <uci.h>

#include "rp_proto.h"

#ifndef ARRAY_SIZE
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#endif

#define RP_MAX_CONN		18	/* stock "fttr max socket links" */
#define RP_MAX_SLAVES		32
#define RP_CONN_IDLE_MS		15000
#define RP_MAX_ALARMS		16
#define RP_MAX_RAW_EVENT	4096
#define RP_MAX_PUSHES		16

/* ------------------------------------------------------------------ */
/* configuration                                                       */

struct rp_push {
	uint32_t event;
	uint8_t *body;
	size_t len;
};

static struct rp_cfg {
	char listen_device[IFNAMSIZ];
	int listen_port;
	int slave_port;
	int debug;
	int mesh_enable;	/* -1 = follow zte_mesh.global.enabled */
	bool push_meshcfg;
	bool push_wanled;
	bool push_ouisn;
	bool push_linkinfo;
	char oui[16];
	char sn[65];
	char wan_interface[32];
	int poll_interval;	/* s, 0 = off (own design) */
	int mf_timeout;		/* s */
	int mgmt_backend;	/* MGMT_AUTO, MGMT_MF or MGMT_ZSCP */
	int zscp_timeout;	/* s; stock master gives up after > 7 s */
	int mf_fallback;	/* unanswered MF requests before auto picks ZSCP */
	int out_read_ms;
	bool allow_wifi_set;
	bool allow_reset;
	int upgrade_port;
	char upgrade_model[32];
	uint8_t master_cap[RP_EV_MAX];
	size_t n_master_cap;
	uint8_t binary_cmpt[RP_EV_MAX];
	size_t n_binary_cmpt;
	struct rp_push extra[RP_MAX_PUSHES];
	size_t n_extra;
} cfg;

static const char *cfg_path = "zte_roompon";
static const char *ubus_path;
/* Slave table kept across daemon restarts (own design, see state_save). */
static const char *state_path = "/var/run/zte-roompon.json";

/* ------------------------------------------------------------------ */
/* state                                                               */

struct rp_slave;

/* Management channel of a slave (own design: choice per slave). */
enum { MGMT_AUTO, MGMT_MF, MGMT_ZSCP };

struct rp_out {
	struct list_head list;
	struct rp_slave *s;
	uint32_t event;
	unsigned int tag;	/* pending request it carries, 0 = none */
	uint8_t *buf;
	size_t len, off;
	struct uloop_fd fd;
	struct uloop_timeout tmo;
	uint8_t *rbuf;
	size_t rlen;
	int state;		/* 0 queued, 1 connecting/sending, 2 reading */
};

struct rp_slave {
	struct list_head list;
	uint8_t mac[6];
	char mac_str[24];	/* as reported, used in MF "MAC" */
	struct in_addr ip;	/* BR0_Address */
	struct in_addr peer;	/* last TCP peer */
	struct in_addr local;	/* our address towards it */
	json_object *cap_slave;
	json_object *cap_bin;
	json_object *br0;
	json_object *sta;	/* station MAC -> last report */
	json_object *sfu_info;	/* MF GET_SFU_INFO, or ZSCP GET_FSU_INFO FSUList */
	json_object *alarms;
	json_object *upgrade;
	json_object *events;	/* id -> last raw body */
	time_t first_seen, last_seen, reg_time, last_out_ok, last_push;
	bool registered;
	bool online;
	bool mf_alive;		/* an MF answer (event 32/33) came from it */
	int mf_misses;		/* MF requests delivered but unanswered, in a row */
	int out_fail;
	struct list_head outq;
	struct rp_out *active;
	struct uloop_timeout reg_timer;
};

struct rp_conn {
	struct list_head list;
	struct uloop_fd fd;
	struct uloop_timeout idle;
	struct in_addr peer, local;
	uint8_t *buf;
	size_t len, cap;
	uint8_t *wbuf;
	size_t wlen, woff;
	size_t pad_expect;	/* trailing NULs from stock PA_JSON_Sender_to_PlugC */
	bool pad_active;
	time_t start;
};

/* A management request waiting for its answer (MF or ZSCP). */
struct rp_mf {
	struct list_head list;
	struct ubus_request_data req;
	struct uloop_timeout tmo;
	uint8_t mac[6];
	int proto;		/* MGMT_MF or MGMT_ZSCP */
	bool deferred;		/* a ubus caller waits (else internal poll) */
	bool sent;		/* the request reached the slave's 23002 */
	unsigned int tag;
	char id[16];		/* ZSCP top-level "id" */
	char seq[12];
	char cmd[48];
};

static LIST_HEAD(slaves);
static LIST_HEAD(conns);
static LIST_HEAD(mf_pending);
static int n_conns, n_slaves;
static struct uloop_fd listen_fd = { .fd = -1 };
static struct ubus_context *ubus;
static struct blob_buf bb;
static uint16_t bin_seq;
static unsigned int mf_seq, zscp_seq, pend_tag;
static int wan_up = -1;
static struct uloop_timeout wan_timer, poll_timer, ubus_retry;
static unsigned long stat_frames_in, stat_frames_bad, stat_out_ok, stat_out_fail;

/* upgrade server (own design) */
static struct {
	struct uloop_fd lfd;
	char path[256];
	char token[33];
	struct in_addr allow;
	time_t expires;
	off_t size;
} upg = { .lfd = { .fd = -1 } };

static void rp_log(int prio, const char *fmt, ...)
	__attribute__((format(printf, 2, 3)));

static void rp_log(int prio, const char *fmt, ...)
{
	va_list ap;

	if (prio == LOG_DEBUG && !cfg.debug)
		return;
	va_start(ap, fmt);
	vsyslog(prio, fmt, ap);
	va_end(ap);
}

static void rp_log_json(const char *what, const char *mac, const char *js)
{
	char *copy;

	if (!cfg.debug || !js)
		return;
	copy = strdup(js);
	if (!copy)
		return;
	rp_mask_secrets(copy);
	syslog(LOG_DEBUG, "%s %s: %.900s", what, mac ? mac : "-", copy);
	free(copy);
}

static void rp_log_hex(const char *what, const uint8_t *p, size_t len)
{
	char line[3 * 32 + 1];
	size_t i, o;

	if (cfg.debug < 2)
		return;
	for (o = 0; o < len && o < 512; o += 32) {
		size_t n = 0;

		for (i = o; i < len && i < o + 32; i++)
			n += snprintf(line + n, sizeof(line) - n, "%02x ", p[i]);
		syslog(LOG_DEBUG, "%s +%04zx: %s", what, o, line);
	}
}

/* ------------------------------------------------------------------ */
/* helpers                                                             */

static int set_nonblock(int fd)
{
	int fl = fcntl(fd, F_GETFL);

	return fl < 0 ? -1 : fcntl(fd, F_SETFL, fl | O_NONBLOCK);
}

static const char *jstr(json_object *o, const char *key)
{
	json_object *v;

	if (!o || !json_object_object_get_ex(o, key, &v))
		return NULL;
	if (!json_object_is_type(v, json_type_string))
		return NULL;
	return json_object_get_string(v);
}

static void jset(json_object **slot, json_object *val)
{
	if (*slot)
		json_object_put(*slot);
	*slot = val;
}

static bool cap_has(json_object *arr, unsigned int id)
{
	const char *name = rp_event_name(id);
	size_t i, n;

	if (!arr || !name || !json_object_is_type(arr, json_type_array))
		return false;
	n = json_object_array_length(arr);
	for (i = 0; i < n; i++) {
		const char *s = json_object_get_string(json_object_array_get_idx(arr, i));

		if (s && rp_event_by_name(s) == (int)id)
			return true;
	}
	return false;
}

/* The slave sends MF answers only when it supports them; unknown caps = try. */
static bool slave_supports(struct rp_slave *s, unsigned int id)
{
	if (!s->cap_slave)
		return true;
	return cap_has(s->cap_slave, id);
}

/* BR0 report CpeRegionCode (a JSON string on the G1615), -1 if absent. */
static int slave_region(const struct rp_slave *s)
{
	json_object *v;
	const char *str;

	if (!s->br0 || !json_object_object_get_ex(s->br0, "CpeRegionCode", &v))
		return -1;
	if (json_object_is_type(v, json_type_int))
		return json_object_get_int(v);
	if (!json_object_is_type(v, json_type_string))
		return -1;
	str = json_object_get_string(v);
	while (*str == ' ')
		str++;
	if (*str < '0' || *str > '9')
		return -1;
	return atoi(str);
}

/*
 * Which channel manages this slave (own design). MF needs mf_mqtt on the
 * slave, which the G1615 cspd does not start on region code 0 (cspd
 * sub_405F8); ZSCP is handled by fttr itself. An MF answer seen from the
 * slave wins; otherwise region code 0, or mf_fallback unanswered MF
 * requests in a row, or a capability list with ZSCP but without MF, pick
 * ZSCP.
 */
static int slave_mgmt(const struct rp_slave *s, const char **why)
{
	const char *dummy;

	if (!why)
		why = &dummy;
	if (cfg.mgmt_backend != MGMT_AUTO) {
		*why = "config";
		return cfg.mgmt_backend;
	}
	if (s->mf_alive) {
		*why = "mf_answered";
		return MGMT_MF;
	}
	if (slave_region(s) == 0) {
		*why = "region_code_0";
		return MGMT_ZSCP;
	}
	if (s->mf_misses >= cfg.mf_fallback) {
		*why = "mf_unanswered";
		return MGMT_ZSCP;
	}
	if (s->cap_slave && !cap_has(s->cap_slave, RP_EV_MF_CMDREQ) &&
	    cap_has(s->cap_slave, RP_EV_ZSCP_OPEREQ)) {
		*why = "capabilities";
		return MGMT_ZSCP;
	}
	*why = "default";
	return MGMT_MF;
}

static const char *mgmt_name(int m)
{
	return m == MGMT_ZSCP ? "zscp" : m == MGMT_MF ? "mf" : "auto";
}

static void read_mac_str(const char *mac_in, char *out, size_t outlen)
{
	snprintf(out, outlen, "%s", mac_in ? mac_in : "");
}

static int local_ipv4(const char *ifname, struct in_addr *out)
{
	struct ifaddrs *ifa, *i;
	int ret = -1;

	if (getifaddrs(&ifa))
		return -1;
	for (i = ifa; i; i = i->ifa_next) {
		if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET)
			continue;
		if (ifname && *ifname && strcmp(i->ifa_name, ifname))
			continue;
		*out = ((struct sockaddr_in *)i->ifa_addr)->sin_addr;
		ret = 0;
		break;
	}
	freeifaddrs(ifa);
	return ret;
}

static void master_mac(uint8_t mac[6])
{
	char path[96], buf[32];
	FILE *f;

	memset(mac, 0, 6);
	snprintf(path, sizeof(path), "/sys/class/net/%s/address",
		 cfg.listen_device[0] ? cfg.listen_device : "br-lan");
	f = fopen(path, "r");
	if (!f)
		return;
	if (fgets(buf, sizeof(buf), f)) {
		buf[strcspn(buf, "\r\n")] = '\0';
		rp_mac_parse(buf, mac);
	}
	fclose(f);
}

/* ------------------------------------------------------------------ */
/* slaves                                                              */

static struct rp_slave *slave_find(const uint8_t mac[6])
{
	struct rp_slave *s;

	list_for_each_entry(s, &slaves, list)
		if (!memcmp(s->mac, mac, 6))
			return s;
	return NULL;
}

/*
 * STA_INFO names the station in MAC and the slave in ParentMac. The
 * G1615 fills ParentMac from its own MAC, but the format is unverified:
 * fall back to the slave that owns the TCP peer address.
 */
static struct rp_slave *slave_find_ip(struct in_addr ip)
{
	struct rp_slave *s;

	if (!ip.s_addr)
		return NULL;
	list_for_each_entry(s, &slaves, list)
		if (s->ip.s_addr == ip.s_addr || s->peer.s_addr == ip.s_addr)
			return s;
	return NULL;
}

static void slave_reg_cb(struct uloop_timeout *t);

static struct rp_slave *slave_get(const char *mac_str)
{
	struct rp_slave *s;
	uint8_t mac[6];

	if (rp_mac_parse(mac_str, mac))
		return NULL;
	s = slave_find(mac);
	if (s)
		return s;
	if (n_slaves >= RP_MAX_SLAVES) {
		rp_log(LOG_WARNING, "slave table full, ignoring %s", mac_str);
		return NULL;
	}
	s = calloc(1, sizeof(*s));
	if (!s)
		return NULL;
	memcpy(s->mac, mac, 6);
	read_mac_str(mac_str, s->mac_str, sizeof(s->mac_str));
	INIT_LIST_HEAD(&s->outq);
	s->sta = json_object_new_object();
	s->alarms = json_object_new_array();
	s->events = json_object_new_object();
	s->first_seen = time(NULL);
	s->reg_timer.cb = slave_reg_cb;
	list_add_tail(&s->list, &slaves);
	n_slaves++;
	rp_log(LOG_NOTICE, "new stock slave %s", s->mac_str);
	return s;
}

static struct ubus_object rp_obj;

static void slave_notify(struct rp_slave *s, const char *type, json_object *data)
{
	char mac[18];

	if (!ubus)
		return;
	rp_mac_fmt17(s->mac, mac);
	blob_buf_init(&bb, 0);
	blobmsg_add_string(&bb, "mac", mac);
	if (data)
		blobmsg_add_json_element(&bb, "data", data);
	ubus_notify(ubus, &rp_obj, type, bb.head, -1);
}

/* ------------------------------------------------------------------ */
/* outgoing messages to <slave>:23002                                  */

static void out_next(struct rp_slave *s);
static void handle_frame(struct rp_frame *f, struct in_addr peer,
			 struct in_addr local, struct rp_conn *c);

static void out_free(struct rp_out *o)
{
	if (o->fd.fd >= 0) {
		uloop_fd_delete(&o->fd);
		close(o->fd.fd);
		o->fd.fd = -1;
	}
	uloop_timeout_cancel(&o->tmo);
	free(o->buf);
	free(o->rbuf);
	free(o);
}

static void out_done(struct rp_out *o, bool ok)
{
	struct rp_slave *s = o->s;
	struct rp_mf *m;
	char mac[18];

	rp_mac_fmt17(s->mac, mac);
	if (ok) {
		/* Only a delivered request may count as unanswered later. */
		if (o->tag)
			list_for_each_entry(m, &mf_pending, list)
				if (m->tag == o->tag)
					m->sent = true;
		stat_out_ok++;
		s->out_fail = 0;
		s->last_out_ok = time(NULL);
		if (!s->online) {
			s->online = true;
			slave_notify(s, "slave.online", NULL);
		}
	} else {
		stat_out_fail++;
		rp_log(LOG_INFO, "send event %u to %s failed", o->event, mac);
		if (++s->out_fail >= 3 && s->online) {
			s->online = false;
			slave_notify(s, "slave.offline", NULL);
		}
	}
	s->active = NULL;
	out_free(o);
	out_next(s);
}

static void out_parse_reply(struct rp_out *o)
{
	size_t off = 0;
	struct rp_frame f;
	int n;

	rp_log_hex("reply on 23002", o->rbuf, o->rlen);
	while (off < o->rlen) {
		n = rp_frame_parse(o->rbuf + off, o->rlen - off, RP_MAX_FRAME, &f);
		if (n <= 0)
			break;
		handle_frame(&f, o->s->ip, o->s->local, NULL);
		off += (size_t)n;
	}
}

static void out_tmo_cb(struct uloop_timeout *t)
{
	struct rp_out *o = container_of(t, struct rp_out, tmo);

	if (o->state == 2) {
		/* Reply window over: the message itself went out. */
		out_parse_reply(o);
		out_done(o, true);
		return;
	}
	out_done(o, false);
}

static void out_fd_cb(struct uloop_fd *u, unsigned int events)
{
	struct rp_out *o = container_of(u, struct rp_out, fd);
	ssize_t n;
	int err = 0;
	socklen_t el = sizeof(err);

	if (o->state == 1) {
		if (getsockopt(u->fd, SOL_SOCKET, SO_ERROR, &err, &el) || err) {
			out_done(o, false);
			return;
		}
		if (!(events & ULOOP_WRITE))
			return;
		while (o->off < o->len) {
			n = send(u->fd, o->buf + o->off, o->len - o->off, MSG_NOSIGNAL);
			if (n < 0) {
				if (errno == EAGAIN || errno == EINTR)
					return;
				out_done(o, false);
				return;
			}
			o->off += (size_t)n;
		}
		/* Sent; wait for an optional binary/JSON answer (stock 0x1e700). */
		o->state = 2;
		uloop_fd_add(u, ULOOP_READ);
		uloop_timeout_set(&o->tmo, cfg.out_read_ms);
		return;
	}

	if (events & ULOOP_READ) {
		uint8_t tmp[2048];
		uint8_t *nb;

		for (;;) {
			n = recv(u->fd, tmp, sizeof(tmp), 0);
			if (n > 0) {
				if (o->rlen + (size_t)n > RP_MAX_FRAME + 5) {
					out_parse_reply(o);
					out_done(o, true);
					return;
				}
				nb = realloc(o->rbuf, o->rlen + (size_t)n);
				if (!nb) {
					out_done(o, true);
					return;
				}
				o->rbuf = nb;
				memcpy(o->rbuf + o->rlen, tmp, (size_t)n);
				o->rlen += (size_t)n;
				continue;
			}
			if (n < 0 && (errno == EAGAIN || errno == EINTR))
				return;
			/* EOF or error: the slave closed the session. */
			out_parse_reply(o);
			out_done(o, true);
			return;
		}
	}
}

static void out_start(struct rp_out *o)
{
	struct rp_slave *s = o->s;
	struct sockaddr_in sa;
	int fd, one = 1;

	if (!s->ip.s_addr) {
		out_done(o, false);
		return;
	}
	fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd < 0) {
		out_done(o, false);
		return;
	}
	set_nonblock(fd);
	setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_port = htons((uint16_t)cfg.slave_port);
	sa.sin_addr = s->ip;
	o->fd.fd = fd;
	o->fd.cb = out_fd_cb;
	o->tmo.cb = out_tmo_cb;
	o->state = 1;
	if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) && errno != EINPROGRESS) {
		out_done(o, false);
		return;
	}
	uloop_fd_add(&o->fd, ULOOP_WRITE);
	uloop_timeout_set(&o->tmo, 3000);
}

static void out_next(struct rp_slave *s)
{
	struct rp_out *o;

	if (s->active || list_empty(&s->outq))
		return;
	o = list_first_entry(&s->outq, struct rp_out, list);
	list_del(&o->list);
	s->active = o;
	out_start(o);
}

static uint16_t next_bin_seq(void)
{
	/* Stock wraps after 10000 (0x1e79c). */
	if (bin_seq > 10000)
		bin_seq = 0;
	return ++bin_seq;
}

/* Queue a binary event master -> slave, tagged with a pending request. */
static int send_event_tag(struct rp_slave *s, uint32_t event, const void *body,
			  size_t blen, unsigned int tag)
{
	struct rp_out *o;
	uint8_t *payload;
	size_t plen;
	char mac[18];

	payload = rp_mevent_build(event, body, blen, next_bin_seq(), &plen);
	if (!payload)
		return -1;
	o = calloc(1, sizeof(*o));
	if (!o) {
		free(payload);
		return -1;
	}
	o->buf = malloc(plen + 5);
	if (!o->buf) {
		free(payload);
		free(o);
		return -1;
	}
	rp_frame_header(o->buf, RP_TYPE_BINARY, plen);
	memcpy(o->buf + 5, payload, plen);
	free(payload);
	o->len = plen + 5;
	o->s = s;
	o->event = event;
	o->tag = tag;
	o->fd.fd = -1;
	o->tmo.cb = out_tmo_cb;
	rp_mac_fmt17(s->mac, mac);
	rp_log(LOG_DEBUG, "queue event %u (%s) to %s, %zu bytes", event,
	       rp_event_name(event) ? rp_event_name(event) : "?", mac, blen);
	/* ZSCP SET_FSU_WLAN_SSID_INFO may carry a Wi-Fi key in clear. */
	if (event != RP_EV_ZSCP_OPEREQ)
		rp_log_hex("tx", o->buf, o->len);
	list_add_tail(&o->list, &s->outq);
	out_next(s);
	return 0;
}

static int send_event(struct rp_slave *s, uint32_t event, const void *body,
		      size_t blen)
{
	return send_event_tag(s, event, body, blen, 0);
}

/* ------------------------------------------------------------------ */
/* registration pushes (stock FTTR_reg_event_deal_with)                */

static int mesh_enabled(void)
{
	struct uci_context *u;
	struct uci_ptr p;
	char path[] = "zte_mesh.global.enabled";
	int on = 0;

	if (cfg.mesh_enable >= 0)
		return cfg.mesh_enable;
	u = uci_alloc_context();
	if (!u)
		return 0;
	if (!uci_lookup_ptr(u, &p, path, true) && (p.flags & UCI_LOOKUP_COMPLETE) &&
	    p.o && p.o->type == UCI_TYPE_STRING)
		on = atoi(p.o->v.string) ? 1 : 0;
	uci_free_context(u);
	return on;
}

static void push_registration(struct rp_slave *s)
{
	uint8_t mesh[RP_MESHCFG_LEN], ouisn[RP_OUISN_LEN], link[RP_LINKINFO_LEN];
	uint8_t led[4], mac[6];
	char oui[16], sn[65];
	size_t i;

	s->last_push = time(NULL);
	if (cfg.push_meshcfg && slave_supports(s, RP_EV_WEB_MASTER_SYNCHRONIZE_SLAVE)) {
		rp_build_meshcfg(mesh, mesh_enabled());
		send_event(s, RP_EV_WEB_MASTER_SYNCHRONIZE_SLAVE, mesh, sizeof(mesh));
	}
	if (cfg.push_wanled && slave_supports(s, RP_EV_WANLEDSTATUS)) {
		rp_build_wanled(led, wan_up > 0);
		send_event(s, RP_EV_WANLEDSTATUS, led, sizeof(led));
	}
	if (cfg.push_ouisn && slave_supports(s, RP_EV_MASTEROUI_ANDSN)) {
		/*
		 * Stock sends its DevInfo ManufacturerOUI and SerialNumber.
		 * Own design default: OUI = LAN MAC OUI, SN = LAN MAC (stable).
		 */
		master_mac(mac);
		if (cfg.oui[0])
			snprintf(oui, sizeof(oui), "%s", cfg.oui);
		else
			snprintf(oui, sizeof(oui), "%02X%02X%02X", mac[0], mac[1], mac[2]);
		if (cfg.sn[0]) {
			snprintf(sn, sizeof(sn), "%s", cfg.sn);
		} else {
			char m12[13];

			rp_mac_fmt12(mac, m12);
			snprintf(sn, sizeof(sn), "%s", m12);
		}
		rp_build_ouisn(ouisn, oui, sn);
		send_event(s, RP_EV_MASTEROUI_ANDSN, ouisn, sizeof(ouisn));
	}
	if (cfg.push_linkinfo && slave_supports(s, RP_EV_LINKINFO)) {
		rp_build_linkinfo(link);
		send_event(s, RP_EV_LINKINFO, link, sizeof(link));
	}
	for (i = 0; i < cfg.n_extra; i++)
		send_event(s, cfg.extra[i].event, cfg.extra[i].body, cfg.extra[i].len);
}

static void slave_reg_cb(struct uloop_timeout *t)
{
	struct rp_slave *s = container_of(t, struct rp_slave, reg_timer);

	push_registration(s);
}

/* ------------------------------------------------------------------ */
/* MF commands (event 31 / 32 / 33)                                    */

static void mf_finish(struct rp_mf *m, json_object *resp, const char *err)
{
	if (m->deferred && ubus) {
		blob_buf_init(&bb, 0);
		blobmsg_add_u8(&bb, "ok", !err);
		blobmsg_add_string(&bb, "cmd", m->cmd);
		blobmsg_add_string(&bb, "mgmt", mgmt_name(m->proto));
		if (err)
			blobmsg_add_string(&bb, "error", err);
		if (resp)
			blobmsg_add_json_element(&bb, "response", resp);
		ubus_send_reply(ubus, &m->req, bb.head);
		ubus_complete_deferred_request(ubus, &m->req, 0);
	}
	uloop_timeout_cancel(&m->tmo);
	list_del(&m->list);
	free(m);
}

/* Log when the channel a slave is managed over changes. */
static void mgmt_note(struct rp_slave *s, int before)
{
	const char *why;
	int now = slave_mgmt(s, &why);

	if (now != before)
		rp_log(LOG_NOTICE, "slave %s now managed over %s (%s)", s->mac_str,
		       mgmt_name(now), why);
}

static void mf_tmo_cb(struct uloop_timeout *t)
{
	struct rp_mf *m = container_of(t, struct rp_mf, tmo);
	struct rp_slave *s = slave_find(m->mac);

	/*
	 * A delivered MF request without an answer: on a G1615 without
	 * mf_mqtt every MF request ends here (own design: count them for
	 * the automatic switch to ZSCP).
	 */
	if (s && m->proto == MGMT_MF && m->sent) {
		int before = slave_mgmt(s, NULL);

		if (s->mf_misses < 1000)
			s->mf_misses++;
		mgmt_note(s, before);
	}
	mf_finish(m, NULL, "timeout");
}

static json_object *mf_find_seq(json_object *root, const char **seq)
{
	static const char *const keys[] = { "return_Parameter", "result", "Result",
					    "Parameter", "parameter" };
	json_object *v;
	size_t i;

	*seq = jstr(root, "SequenceId");
	if (*seq)
		return root;
	for (i = 0; i < ARRAY_SIZE(keys); i++) {
		if (json_object_object_get_ex(root, keys[i], &v) &&
		    json_object_is_type(v, json_type_object)) {
			*seq = jstr(v, "SequenceId");
			if (*seq)
				return v;
		}
	}
	return NULL;
}

static void mf_handle_resp(struct rp_slave *s, json_object *root)
{
	struct rp_mf *m, *tmp;
	const char *seq, *cmd;
	json_object *inner = mf_find_seq(root, &seq);

	if (!inner)
		return;
	cmd = jstr(inner, "CmdType");
	if (cmd && !strcmp(cmd, "GET_SFU_INFO"))
		jset(&s->sfu_info, json_object_get(inner));
	list_for_each_entry_safe(m, tmp, &mf_pending, list) {
		if (m->proto != MGMT_MF || memcmp(m->mac, s->mac, 6) || strcmp(m->seq, seq))
			continue;
		mf_finish(m, root, NULL);
		return;
	}
}

/*
 * Build and queue an MF request. params: optional extra fields.
 * Returns the SequenceId string in seq_out.
 */
static int mf_send(struct rp_slave *s, const char *cmd, json_object *params,
		   char *seq_out, size_t seq_len, unsigned int tag)
{
	json_object *root, *p;
	const char *js;
	char seq[12];
	int ret;

	if (++mf_seq > 99999)
		mf_seq = 1;
	snprintf(seq, sizeof(seq), "%u", mf_seq);
	root = json_object_new_object();
	p = json_object_new_object();
	json_object_object_add(p, "CmdType", json_object_new_string(cmd));
	json_object_object_add(p, "SequenceId", json_object_new_string(seq));
	json_object_object_add(p, "MAC", json_object_new_string(s->mac_str));
	if (params && json_object_is_type(params, json_type_object)) {
		json_object_object_foreach(params, k, v) {
			if (!strcmp(k, "CmdType") || !strcmp(k, "SequenceId") ||
			    !strcmp(k, "MAC"))
				continue;
			json_object_object_add(p, k, json_object_get(v));
		}
	}
	json_object_object_add(root, "Parameter", p);
	js = json_object_to_json_string_ext(root, JSON_C_TO_STRING_PLAIN);
	rp_log_json("mf tx", s->mac_str, js);
	/* Stock sends strlen() bytes, no NUL (mf_mqtt 0x55064). */
	ret = send_event_tag(s, RP_EV_MF_CMDREQ, js, strlen(js), tag);
	json_object_put(root);
	if (seq_out)
		snprintf(seq_out, seq_len, "%s", seq);
	return ret;
}

/* ------------------------------------------------------------------ */
/* ZSCP commands (event 17 / 16)                                       */

static void strip_secrets(json_object *o)
{
	json_object_object_del(o, "VrDat");
	json_object_object_del(o, "PWD");
	json_object_object_del(o, "Password");
	json_object_object_del(o, "KeyPassphrase");
	json_object_object_del(o, "PreSharedKey");
}

/* GET_FSU_WLAN_SSID_INFO has the PSK in clear in result.FSUList.List[].PWD. */
static void strip_secrets_deep(json_object *o, int depth)
{
	size_t i, n;

	if (!o || depth > 8)
		return;
	if (json_object_is_type(o, json_type_object)) {
		strip_secrets(o);
		json_object_object_foreach(o, k, v) {
			(void)k;
			strip_secrets_deep(v, depth + 1);
		}
	} else if (json_object_is_type(o, json_type_array)) {
		n = json_object_array_length(o);
		for (i = 0; i < n; i++)
			strip_secrets_deep(json_object_array_get_idx(o, i), depth + 1);
	}
}

/*
 * Build and queue a ZSCP request (layout: rp_proto.h). The id and
 * SequenceId go into m; the stock master sends the text without NUL.
 */
static int zscp_send(struct rp_slave *s, struct rp_mf *m,
		     const char *const *kv, size_t nkv)
{
	char *js;
	int ret;

	if (++zscp_seq > 99999)
		zscp_seq = 1;
	snprintf(m->seq, sizeof(m->seq), "%u", zscp_seq);
	snprintf(m->id, sizeof(m->id), "zwrt%u", zscp_seq);
	js = rp_zscp_req_build(m->id, m->cmd, m->seq, kv, nkv);
	if (!js)
		return -1;
	/* rp_log_json masks PWD in its copy. */
	rp_log_json("zscp tx", s->mac_str, js);
	ret = send_event_tag(s, RP_EV_ZSCP_OPEREQ, js, strlen(js), m->tag);
	free(js);
	return ret;
}

static void zscp_handle_resp(struct rp_slave *s, json_object *root)
{
	struct rp_mf *m, *tmp;
	json_object *res, *v;
	const char *cmd, *seq, *st, *id;
	char idbuf[24], err[96];
	bool ok;

	strip_secrets_deep(root, 0);
	rp_log_json("zscp rx", s->mac_str,
		    json_object_to_json_string_ext(root, JSON_C_TO_STRING_PLAIN));
	if (!json_object_object_get_ex(root, "result", &res) ||
	    !json_object_is_type(res, json_type_object))
		return;
	cmd = jstr(res, "CmdType");
	seq = jstr(res, "SequenceId");
	st = jstr(res, "Status");
	id = jstr(root, "id");
	if (!id && json_object_object_get_ex(root, "id", &v) &&
	    json_object_is_type(v, json_type_int)) {
		snprintf(idbuf, sizeof(idbuf), "%" PRId64, json_object_get_int64(v));
		id = idbuf;
	}
	/* Unsupported ops and most failures: errCode "0", Status "-1". */
	ok = st && !strcmp(st, "0");
	if (ok && cmd && !strcmp(cmd, "GET_FSU_INFO") &&
	    json_object_object_get_ex(res, "FSUList", &v)) {
		if (json_object_is_type(v, json_type_array) && json_object_array_length(v))
			v = json_object_array_get_idx(v, 0);
		if (json_object_is_type(v, json_type_object))
			jset(&s->sfu_info, json_object_get(v));
	}
	if (!seq)
		return;
	list_for_each_entry_safe(m, tmp, &mf_pending, list) {
		if (m->proto != MGMT_ZSCP || memcmp(m->mac, s->mac, 6) || strcmp(m->seq, seq))
			continue;
		if ((id && strcmp(m->id, id)) || (cmd && strcmp(m->cmd, cmd)))
			continue;
		snprintf(err, sizeof(err),
			 "slave answered Status %s (failed, or not supported by the slave)",
			 st ? st : "(none)");
		mf_finish(m, root, ok ? NULL : err);
		return;
	}
}

/*
 * Send an MF or ZSCP request and keep it pending until its answer or the
 * timeout. ctx == NULL: internal request (poll), no ubus reply.
 */
static int mgmt_call(struct ubus_context *ctx, struct ubus_request_data *req,
		     struct rp_slave *s, int proto, const char *cmd,
		     json_object *params, const char *const *kv, size_t nkv,
		     int tmo_s)
{
	struct rp_mf *m;
	int ret;

	m = calloc(1, sizeof(*m));
	if (!m)
		return UBUS_STATUS_UNKNOWN_ERROR;
	memcpy(m->mac, s->mac, 6);
	m->proto = proto;
	snprintf(m->cmd, sizeof(m->cmd), "%s", cmd);
	if (!++pend_tag)
		++pend_tag;
	m->tag = pend_tag;
	m->tmo.cb = mf_tmo_cb;
	/* In the list before sending: out_done marks it delivered. */
	list_add_tail(&m->list, &mf_pending);
	if (proto == MGMT_ZSCP)
		ret = zscp_send(s, m, kv, nkv);
	else
		ret = mf_send(s, cmd, params, m->seq, sizeof(m->seq), m->tag);
	if (ret) {
		list_del(&m->list);
		free(m);
		return UBUS_STATUS_UNKNOWN_ERROR;
	}
	if (ctx) {
		m->deferred = true;
		ubus_defer_request(ctx, req, &m->req);
	}
	if (tmo_s <= 0)
		tmo_s = proto == MGMT_ZSCP ? cfg.zscp_timeout : cfg.mf_timeout;
	uloop_timeout_set(&m->tmo, tmo_s * 1000);
	return 0;
}

/* An internal (poll) request for this slave is still open. */
static bool poll_pending(const struct rp_slave *s)
{
	struct rp_mf *m;

	list_for_each_entry(m, &mf_pending, list)
		if (!m->deferred && !memcmp(m->mac, s->mac, 6))
			return true;
	return false;
}

/* ------------------------------------------------------------------ */
/* inbound JSON                                                        */

static void conn_reply(struct rp_conn *c, json_object *resp);

static void touch_slave(struct rp_slave *s, struct in_addr peer, struct in_addr local)
{
	s->last_seen = time(NULL);
	if (peer.s_addr)
		s->peer = peer;
	if (local.s_addr)
		s->local = local;
	if (!s->online) {
		s->online = true;
		s->out_fail = 0;
		slave_notify(s, "slave.online", NULL);
	}
}

/*
 * The G1615 reports BR0_ADDRESS only when its LAN route comes up
 * (Roompon_Slave_Handle_UpMsg, fttr sub_2F388), so a restarted daemon
 * would not know its slaves until they reboot. Keep the registration
 * (MAC, addresses, capabilities, report without secrets) in a tmpfs file.
 * Own design: the stock master never restarts its daemon on a save.
 */
static void state_save(void)
{
	json_object *arr = json_object_new_array();
	struct rp_slave *s;
	char tmp[256], ip[INET_ADDRSTRLEN];

	list_for_each_entry(s, &slaves, list) {
		json_object *e;

		if (!s->registered)
			continue;
		e = json_object_new_object();
		json_object_object_add(e, "mac", json_object_new_string(s->mac_str));
		json_object_object_add(e, "ip", json_object_new_string(
			inet_ntop(AF_INET, &s->ip, ip, sizeof(ip)) ? ip : ""));
		json_object_object_add(e, "local", json_object_new_string(
			inet_ntop(AF_INET, &s->local, ip, sizeof(ip)) ? ip : ""));
		json_object_object_add(e, "reg_time", json_object_new_int64((int64_t)s->reg_time));
		if (s->cap_slave)
			json_object_object_add(e, "cap_slave", json_object_get(s->cap_slave));
		if (s->cap_bin)
			json_object_object_add(e, "cap_bin", json_object_get(s->cap_bin));
		if (s->br0)
			json_object_object_add(e, "br0", json_object_get(s->br0));
		json_object_array_add(arr, e);
	}
	snprintf(tmp, sizeof(tmp), "%s.tmp", state_path);
	if (json_object_to_file_ext(tmp, arr, JSON_C_TO_STRING_PLAIN) == 0)
		rename(tmp, state_path);
	else
		unlink(tmp);
	json_object_put(arr);
}

static void state_load(void)
{
	json_object *arr = json_object_from_file(state_path);
	size_t i, n;

	if (!arr)
		return;
	if (!json_object_is_type(arr, json_type_array)) {
		json_object_put(arr);
		return;
	}
	n = json_object_array_length(arr);
	for (i = 0; i < n; i++) {
		json_object *e = json_object_array_get_idx(arr, i), *v;
		const char *mac = jstr(e, "mac"), *ip = jstr(e, "ip"), *lo = jstr(e, "local");
		struct rp_slave *s;

		if (!mac || !ip || !(s = slave_get(mac)))
			continue;
		if (inet_pton(AF_INET, ip, &s->ip) != 1)
			continue;
		if (lo)
			(void)inet_pton(AF_INET, lo, &s->local);
		if (json_object_object_get_ex(e, "reg_time", &v))
			s->reg_time = (time_t)json_object_get_int64(v);
		if (json_object_object_get_ex(e, "cap_slave", &v))
			jset(&s->cap_slave, json_object_get(v));
		if (json_object_object_get_ex(e, "cap_bin", &v))
			jset(&s->cap_bin, json_object_get(v));
		if (json_object_object_get_ex(e, "br0", &v) &&
		    json_object_is_type(v, json_type_object))
			jset(&s->br0, json_object_get(v));
		/* registered, offline until the slave talks or answers again */
		s->registered = true;
		s->last_push = time(NULL);
		rp_log(LOG_NOTICE, "restored stock slave %s at %s", s->mac_str, ip);
	}
	json_object_put(arr);
}

static json_object *build_cap_reply(void)
{
	json_object *root = json_object_new_object();
	json_object *p = json_object_new_object();
	json_object *mc = json_object_new_array();
	json_object *bc = json_object_new_array();
	char tmp[96];
	size_t i;

	for (i = 0; i < cfg.n_master_cap; i++) {
		const char *n = rp_event_name(cfg.master_cap[i]);

		if (!n)
			continue;
		snprintf(tmp, sizeof(tmp), "%u/%s", cfg.master_cap[i], n);
		json_object_array_add(mc, json_object_new_string(tmp));
	}
	for (i = 0; i < cfg.n_binary_cmpt; i++) {
		const char *n = rp_event_name(cfg.binary_cmpt[i]);

		if (n)
			json_object_array_add(bc, json_object_new_string(n));
	}
	json_object_object_add(root, "rpcMethod", json_object_new_string("Response"));
	json_object_object_add(p, "CmdType", json_object_new_string("ROOMPON_SLAVE_REPORT_CAP"));
	json_object_object_add(p, "Status", json_object_new_string("0"));
	json_object_object_add(p, "MasterCapInStr", mc);
	json_object_object_add(p, "BinaryCmptlist", bc);
	json_object_object_add(root, "parameter", p);
	return root;
}

static void handle_json(const char *js, struct in_addr peer, struct in_addr local,
			struct rp_conn *c)
{
	json_object *root, *p, *resp = NULL, *v;
	const char *method, *cmd, *mac;
	struct rp_slave *s = NULL;
	char ipbuf[INET_ADDRSTRLEN];

	root = json_tokener_parse(js);
	if (!root || !json_object_is_type(root, json_type_object)) {
		stat_frames_bad++;
		rp_log(LOG_INFO, "bad JSON from %s", inet_ntop(AF_INET, &peer, ipbuf, sizeof(ipbuf)));
		if (root)
			json_object_put(root);
		return;
	}
	method = jstr(root, "rpcMethod");
	if (!json_object_object_get_ex(root, "parameter", &p) ||
	    !json_object_is_type(p, json_type_object)) {
		rp_log_json("rx unhandled", NULL, js);
		json_object_put(root);
		return;
	}
	cmd = jstr(p, "CmdType");
	mac = jstr(p, "MAC");
	rp_log_json("rx", mac, js);
	if (!cmd || (method && strcmp(method, "Post"))) {
		json_object_put(root);
		return;
	}

	if (!strcmp(cmd, "ROOMPON_SLAVE_REPORT_CAP")) {
		s = slave_get(mac);
		if (s) {
			touch_slave(s, peer, local);
			if (json_object_object_get_ex(p, "SlaveApiCapInStr", &v))
				jset(&s->cap_slave, json_object_get(v));
			if (json_object_object_get_ex(p, "BinaryCmptlist", &v))
				jset(&s->cap_bin, json_object_get(v));
			if (s->registered)
				state_save();
		}
		resp = build_cap_reply();
	} else if (!strcmp(cmd, "ROOMPON_SLAVE_REPORT_BR0_ADDRESS")) {
		const char *br0 = jstr(p, "BR0_Address");
		json_object *copy, *pp;

		s = slave_get(mac);
		if (s) {
			int old_rc = slave_region(s), before = slave_mgmt(s, NULL);

			/*
			 * REPORT_CAP sends colon-separated lowercase MAC while
			 * BR0_ADDRESS sends the 12-char uppercase MAC used in
			 * MF Parameter.MAC; prefer the BR0_ADDRESS spelling.
			 */
			if (mac && *mac)
				read_mac_str(mac, s->mac_str, sizeof(s->mac_str));
			touch_slave(s, peer, local);
			if (br0 && inet_pton(AF_INET, br0, &s->ip) != 1)
				s->ip = peer;
			else if (!br0)
				s->ip = peer;
			copy = json_object_new_object();
			json_object_object_foreach(p, k, val)
				json_object_object_add(copy, k, json_object_get(val));
			strip_secrets(copy);
			jset(&s->br0, copy);
			/* New region code: whether mf_mqtt runs may have changed. */
			if (slave_region(s) != old_rc) {
				s->mf_alive = false;
				s->mf_misses = 0;
			}
			mgmt_note(s, s->registered ? before : -1);
			if (!s->registered) {
				s->registered = true;
				s->reg_time = time(NULL);
				slave_notify(s, "slave.registered", NULL);
				rp_log(LOG_NOTICE, "stock slave %s registered at %s", s->mac_str,
				       inet_ntop(AF_INET, &s->ip, ipbuf, sizeof(ipbuf)));
			}
			state_save();
			/* Stock runs the pushes per report; rate-limit to 10 s. */
			if (time(NULL) - s->last_push >= 10)
				uloop_timeout_set(&s->reg_timer, 300);
		}
		/* Stock answer has no rpcMethod (AV5 0x21dc0). */
		resp = json_object_new_object();
		pp = json_object_new_object();
		json_object_object_add(pp, "CmdType",
				       json_object_new_string("ROOMPON_SLAVE_REPORT_BR0_ADDRESS"));
		json_object_object_add(pp, "Status", json_object_new_string("0"));
		json_object_object_add(resp, "parameter", pp);
	} else if (!strcmp(cmd, "ROOMPON_SLAVE_REPORT_STA_INFO")) {
		const char *parent = jstr(p, "ParentMac");
		const char *off = jstr(p, "Ifoffline");
		uint8_t pm[6], sm[6];
		char key[18];

		if (parent && !rp_mac_parse(parent, pm))
			s = slave_find(pm);
		if (!s)
			s = slave_find_ip(peer);
		if (s && mac && !rp_mac_parse(mac, sm)) {
			touch_slave(s, peer, local);
			rp_mac_fmt17(sm, key);
			if (off && !strcmp(off, "true")) {
				json_object_object_del(s->sta, key);
			} else {
				json_object *e = json_object_new_object();

				json_object_object_foreach(p, k, val)
					if (strcmp(k, "CmdType"))
						json_object_object_add(e, k, json_object_get(val));
				json_object_object_add(e, "time",
						       json_object_new_int64((int64_t)time(NULL)));
				json_object_object_add(s->sta, key, e);
			}
		}
		/* Stock answer: {"Status":"0"} only (AV5 0x1a1c0). */
		resp = json_object_new_object();
		json_object_object_add(resp, "Status", json_object_new_string("0"));
	} else {
		rp_log(LOG_INFO, "unknown CmdType %s", cmd);
	}

	if (resp) {
		if (c)
			conn_reply(c, resp);
		json_object_put(resp);
	}
	json_object_put(root);
}

/* ------------------------------------------------------------------ */
/* inbound binary events                                               */

static void store_raw_event(struct rp_slave *s, uint32_t ev, const uint8_t *b, size_t len)
{
	static const char hx[] = "0123456789abcdef";
	json_object *e = json_object_new_object();
	char key[12];
	size_t n = len > RP_MAX_RAW_EVENT ? RP_MAX_RAW_EVENT : len, i;
	/* ZSCP answers may hold a Wi-Fi key in clear: keep length only. */
	char *hex = ev == RP_EV_ZSCP_OPERESP ? NULL : malloc(n * 2 + 1);

	if (hex) {
		for (i = 0; i < n; i++) {
			hex[i * 2] = hx[b[i] >> 4];
			hex[i * 2 + 1] = hx[b[i] & 15];
		}
		hex[n * 2] = '\0';
		json_object_object_add(e, "hex", json_object_new_string(hex));
		free(hex);
	}
	json_object_object_add(e, "len", json_object_new_int((int)len));
	json_object_object_add(e, "time", json_object_new_int64((int64_t)time(NULL)));
	snprintf(key, sizeof(key), "%u", ev);
	json_object_object_add(s->events, key, e);
}

static json_object *parse_body_json(const uint8_t *b, size_t len)
{
	char *txt;
	json_object *o;
	size_t n = len;

	while (n && b[n - 1] == '\0')
		n--;
	if (!n || memchr(b, '\0', n))
		return NULL;
	txt = malloc(n + 1);
	if (!txt)
		return NULL;
	memcpy(txt, b, n);
	txt[n] = '\0';
	o = json_tokener_parse(txt);
	free(txt);
	if (o && !json_object_is_type(o, json_type_object)) {
		json_object_put(o);
		o = NULL;
	}
	return o;
}

static void handle_binary(const uint8_t *p, size_t len, struct in_addr peer,
			  struct in_addr local)
{
	struct rp_sevent ev;
	struct rp_slave *s;
	json_object *o;
	char mac[18], *txt;
	size_t tlen;
	int before;

	if (rp_sevent_parse(p, len, &ev)) {
		stat_frames_bad++;
		return;
	}
	s = slave_find(ev.mac);
	rp_mac_fmt17(ev.mac, mac);
	if (!s) {
		/* Events only follow a registration; keep the first sighting. */
		rp_log(LOG_INFO, "event %u from unknown slave %s", ev.event, mac);
		return;
	}
	touch_slave(s, peer, local);
	rp_log(LOG_DEBUG, "rx event %u (%s) from %s, %zu bytes", ev.event,
	       rp_event_name(ev.event) ? rp_event_name(ev.event) : "?", mac, ev.len);
	store_raw_event(s, ev.event, ev.body, ev.len);

	if (ev.event == RP_EV_MF_CMDRESP || ev.event == RP_EV_MF_REPORT) {
		/* mf_mqtt runs on this slave. */
		before = slave_mgmt(s, NULL);
		s->mf_alive = true;
		s->mf_misses = 0;
		mgmt_note(s, before);
	}

	switch (ev.event) {
	case RP_EV_ZSCP_OPERESP:
		txt = rp_zscp_body_text(ev.body, ev.len, RP_MAX_INFLATE, &tlen);
		o = txt ? json_tokener_parse(txt) : NULL;
		free(txt);
		if (o && json_object_is_type(o, json_type_object)) {
			zscp_handle_resp(s, o);
		} else {
			stat_frames_bad++;
			rp_log(LOG_INFO, "bad ZSCP answer from %s (%zu bytes)", mac, ev.len);
		}
		if (o)
			json_object_put(o);
		break;
	case RP_EV_MF_CMDRESP:
		o = parse_body_json(ev.body, ev.len);
		if (o) {
			rp_log_json("mf rx", s->mac_str,
				    json_object_to_json_string_ext(o, JSON_C_TO_STRING_PLAIN));
			mf_handle_resp(s, o);
			json_object_put(o);
		}
		break;
	case RP_EV_MF_REPORT:
		o = parse_body_json(ev.body, ev.len);
		if (o) {
			const char *seq;

			jset(&s->upgrade, json_object_get(o));
			slave_notify(s, "slave.report", o);
			if (mf_find_seq(o, &seq))
				mf_handle_resp(s, o);
			json_object_put(o);
		}
		break;
	case RP_EV_MF_ALARM:
	case RP_EV_ZSCP_ALARM:
		o = parse_body_json(ev.body, ev.len);
		if (o) {
			json_object_object_add(o, "event", json_object_new_int((int)ev.event));
			json_object_object_add(o, "time", json_object_new_int64((int64_t)time(NULL)));
			slave_notify(s, "slave.alarm", o);
			json_object_array_add(s->alarms, o);
			while (json_object_array_length(s->alarms) > RP_MAX_ALARMS)
				json_object_array_del_idx(s->alarms, 0, 1);
		}
		break;
	default:
		break;
	}
}

static void handle_frame(struct rp_frame *f, struct in_addr peer,
			 struct in_addr local, struct rp_conn *c)
{
	char *txt;
	size_t tlen;

	stat_frames_in++;
	switch (f->type) {
	case RP_TYPE_JSON:
		txt = malloc(f->len + 1);
		if (!txt)
			return;
		memcpy(txt, f->payload, f->len);
		txt[f->len] = '\0';
		handle_json(txt, peer, local, c);
		free(txt);
		break;
	case RP_TYPE_ZLIB:
		txt = rp_inflate(f->payload, f->len, RP_MAX_INFLATE, &tlen);
		if (!txt) {
			stat_frames_bad++;
			rp_log(LOG_INFO, "zlib frame failed to inflate");
			return;
		}
		if (c && (f->flags & RP_FRAME_F_STOCK_ZLIB)) {
			c->pad_expect = rp_stock_zlib_pad_len(tlen, f->len + 6);
			c->pad_active = false;
		}
		handle_json(txt, peer, local, c);
		free(txt);
		break;
	case RP_TYPE_BINARY:
		handle_binary(f->payload, f->len, peer, local);
		break;
	default:
		stat_frames_bad++;
		break;
	}
}

/* ------------------------------------------------------------------ */
/* inbound connections on 23003                                        */

static void conn_close(struct rp_conn *c)
{
	uloop_fd_delete(&c->fd);
	close(c->fd.fd);
	uloop_timeout_cancel(&c->idle);
	list_del(&c->list);
	n_conns--;
	free(c->buf);
	free(c->wbuf);
	free(c);
}

static void conn_flush(struct rp_conn *c)
{
	ssize_t n;

	while (c->woff < c->wlen) {
		n = send(c->fd.fd, c->wbuf + c->woff, c->wlen - c->woff, MSG_NOSIGNAL);
		if (n < 0) {
			if (errno == EAGAIN || errno == EINTR) {
				uloop_fd_add(&c->fd, ULOOP_READ | ULOOP_WRITE);
				return;
			}
			free(c->wbuf);
			c->wbuf = NULL;
			c->woff = c->wlen = 0;
			return;
		}
		c->woff += (size_t)n;
	}
	free(c->wbuf);
	c->wbuf = NULL;
	c->wlen = c->woff = 0;
	uloop_fd_add(&c->fd, ULOOP_READ);
}

static void conn_reply(struct rp_conn *c, json_object *resp)
{
	const char *js = json_object_to_json_string_ext(resp, JSON_C_TO_STRING_PLAIN);
	size_t jl = strlen(js);
	uint8_t *nb;

	rp_log_json("tx", NULL, js);
	/* Stock answers type 1, uncompressed (PA_JSON_Sender_to_PlugC a3=0). */
	nb = realloc(c->wbuf, c->wlen + jl + 5);
	if (!nb)
		return;
	c->wbuf = nb;
	rp_frame_header(c->wbuf + c->wlen, RP_TYPE_JSON, jl);
	memcpy(c->wbuf + c->wlen + 5, js, jl);
	c->wlen += jl + 5;
	conn_flush(c);
}

static void conn_idle_cb(struct uloop_timeout *t)
{
	conn_close(container_of(t, struct rp_conn, idle));
}

static void conn_drain_pad(struct rp_conn *c)
{
	size_t n = 0;

	if (!c->pad_expect || !c->len)
		return;
	if (!c->pad_active) {
		/*
		 * Stock PA_JSON_Sender_to_PlugC(compress=1) sends strlen(json)+5
		 * bytes despite framing only 4 + 2 + zlen bytes, padding the tail
		 * with NULs. Wait for four NULs (flen==0 is never valid) so an
		 * unpadded pipelined frame starting with 00 00 hi lo is not eaten.
		 */
		if (c->len < 4 || c->pad_expect < 4)
			return;
		if (c->buf[0] || c->buf[1] || c->buf[2] || c->buf[3]) {
			c->pad_expect = 0;
			return;
		}
		c->pad_active = true;
	}
	while (n < c->len && n < c->pad_expect && c->buf[n] == 0)
		n++;
	if (n) {
		memmove(c->buf, c->buf + n, c->len - n);
		c->len -= n;
		c->pad_expect -= n;
	}
	if (!c->pad_expect || (c->len && c->buf[0] != 0)) {
		c->pad_expect = 0;
		c->pad_active = false;
	}
}

static void conn_fd_cb(struct uloop_fd *u, unsigned int events)
{
	struct rp_conn *c = container_of(u, struct rp_conn, fd);
	struct rp_frame f;
	ssize_t n;
	int used;

	if (events & ULOOP_WRITE)
		conn_flush(c);
	if (!(events & ULOOP_READ))
		return;
	for (;;) {
		if (c->len == c->cap) {
			size_t ncap = c->cap ? c->cap * 2 : 4096;
			uint8_t *nb;

			if (ncap > RP_MAX_FRAME + 8) {
				stat_frames_bad++;
				conn_close(c);
				return;
			}
			nb = realloc(c->buf, ncap);
			if (!nb) {
				conn_close(c);
				return;
			}
			c->buf = nb;
			c->cap = ncap;
		}
		n = recv(u->fd, c->buf + c->len, c->cap - c->len, 0);
		if (n < 0 && (errno == EAGAIN || errno == EINTR))
			break;
		if (n <= 0) {
			conn_close(c);
			return;
		}
		c->len += (size_t)n;
		for (;;) {
			conn_drain_pad(c);
			used = rp_frame_parse(c->buf, c->len, RP_MAX_FRAME, &f);
			if (used == 0)
				break;
			if (used < 0) {
				stat_frames_bad++;
				rp_log(LOG_INFO, "bad frame length, closing");
				conn_close(c);
				return;
			}
			c->pad_expect = 0;
			c->pad_active = false;
			/*
			 * len, type 2, MAC[6], event: a ZSCP answer may hold a
			 * Wi-Fi key in clear (GET_FSU_WLAN_SSID_INFO), no dump.
			 */
			if (!(used >= 15 && c->buf[4] == RP_TYPE_BINARY && !c->buf[11] &&
			      !c->buf[12] && !c->buf[13] && c->buf[14] == RP_EV_ZSCP_OPERESP))
				rp_log_hex("rx", c->buf, (size_t)used);
			handle_frame(&f, c->peer, c->local, c);
			memmove(c->buf, c->buf + used, c->len - (size_t)used);
			c->len -= (size_t)used;
		}
	}
	uloop_timeout_set(&c->idle, RP_CONN_IDLE_MS);
}

static void listen_cb(struct uloop_fd *u, unsigned int events)
{
	struct sockaddr_in sa, la;
	socklen_t sl, ll;
	struct rp_conn *c;
	int fd;

	(void)events;
	for (;;) {
		sl = sizeof(sa);
		fd = accept4(u->fd, (struct sockaddr *)&sa, &sl, SOCK_NONBLOCK | SOCK_CLOEXEC);
		if (fd < 0)
			return;
		if (n_conns >= RP_MAX_CONN) {
			/* Stock closes the oldest session (LmTcpAcceptSession). */
			struct rp_conn *old = list_first_entry(&conns, struct rp_conn, list);

			conn_close(old);
		}
		c = calloc(1, sizeof(*c));
		if (!c) {
			close(fd);
			continue;
		}
		ll = sizeof(la);
		if (!getsockname(fd, (struct sockaddr *)&la, &ll))
			c->local = la.sin_addr;
		c->peer = sa.sin_addr;
		c->start = time(NULL);
		c->fd.fd = fd;
		c->fd.cb = conn_fd_cb;
		c->idle.cb = conn_idle_cb;
		list_add_tail(&c->list, &conns);
		n_conns++;
		uloop_fd_add(&c->fd, ULOOP_READ);
		uloop_timeout_set(&c->idle, RP_CONN_IDLE_MS);
	}
}

static int open_listener(void)
{
	struct sockaddr_in sa;
	int fd, one = 1;

	fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd < 0)
		return -1;
	setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	if (cfg.listen_device[0] &&
	    setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, cfg.listen_device,
		       (socklen_t)strlen(cfg.listen_device) + 1)) {
		rp_log(LOG_ERR, "bind to %s: %s", cfg.listen_device, strerror(errno));
		close(fd);
		return -1;
	}
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_port = htons((uint16_t)cfg.listen_port);
	if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) || listen(fd, 16)) {
		rp_log(LOG_ERR, "listen on %d: %s", cfg.listen_port, strerror(errno));
		close(fd);
		return -1;
	}
	set_nonblock(fd);
	listen_fd.fd = fd;
	listen_fd.cb = listen_cb;
	uloop_fd_add(&listen_fd, ULOOP_READ);
	rp_log(LOG_NOTICE, "listening on %s:%d", cfg.listen_device[0] ? cfg.listen_device : "*",
	       cfg.listen_port);
	return 0;
}

/* ------------------------------------------------------------------ */
/* upgrade image server (own design: stock gets UpgURL from the app)   */

static void upg_stop(void)
{
	if (upg.lfd.fd >= 0) {
		uloop_fd_delete(&upg.lfd);
		close(upg.lfd.fd);
		upg.lfd.fd = -1;
	}
	upg.path[0] = '\0';
}

static void upg_serve(int fd, struct in_addr peer)
{
	char req[1024], hdr[256], want[64];
	ssize_t n;
	size_t got = 0;
	int img = -1;
	struct timeval tv = { .tv_sec = 5 };

	/*
	 * Blocking with timeouts in a child keeps the main loop free while a
	 * 30 MB image goes out.
	 */
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	tv.tv_sec = 60;
	setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
	while (got < sizeof(req) - 1) {
		n = recv(fd, req + got, sizeof(req) - 1 - got, 0);
		if (n <= 0)
			goto out;
		got += (size_t)n;
		req[got] = '\0';
		if (strstr(req, "\r\n\r\n") || strstr(req, "\n\n"))
			break;
	}
	snprintf(want, sizeof(want), "GET /fw/%s.bin ", upg.token);
	if (upg.allow.s_addr && peer.s_addr != upg.allow.s_addr)
		goto deny;
	if (strncmp(req, want, strlen(want)) || time(NULL) > upg.expires)
		goto deny;
	img = open(upg.path, O_RDONLY | O_CLOEXEC);
	if (img < 0)
		goto deny;
	n = snprintf(hdr, sizeof(hdr),
		     "HTTP/1.0 200 OK\r\nContent-Type: application/octet-stream\r\n"
		     "Content-Length: %lld\r\nConnection: close\r\n\r\n",
		     (long long)upg.size);
	if (send(fd, hdr, (size_t)n, MSG_NOSIGNAL) != n)
		goto out;
	for (;;) {
		char buf[16384];
		ssize_t r = read(img, buf, sizeof(buf)), w, o = 0;

		if (r <= 0)
			break;
		while (o < r) {
			w = send(fd, buf + o, (size_t)(r - o), MSG_NOSIGNAL);
			if (w <= 0)
				goto out;
			o += w;
		}
	}
	goto out;
deny:
	n = snprintf(hdr, sizeof(hdr), "HTTP/1.0 404 Not Found\r\nConnection: close\r\n\r\n");
	if (send(fd, hdr, (size_t)n, MSG_NOSIGNAL) < 0)
		goto out;
out:
	if (img >= 0)
		close(img);
	close(fd);
}

static void upg_accept_cb(struct uloop_fd *u, unsigned int events)
{
	struct sockaddr_in sa;
	socklen_t sl = sizeof(sa);
	pid_t pid;
	int fd;

	(void)events;
	fd = accept4(u->fd, (struct sockaddr *)&sa, &sl, SOCK_CLOEXEC);
	if (fd < 0)
		return;
	if (time(NULL) > upg.expires) {
		close(fd);
		upg_stop();
		return;
	}
	pid = fork();
	if (pid == 0) {
		struct rp_conn *c;

		/* The child only streams the file: drop the daemon's sockets. */
		if (listen_fd.fd >= 0)
			close(listen_fd.fd);
		close(upg.lfd.fd);
		list_for_each_entry(c, &conns, list)
			close(c->fd.fd);
		upg_serve(fd, sa.sin_addr);
		_exit(0);
	}
	close(fd);
	if (pid > 0)
		rp_log(LOG_NOTICE, "serving upgrade image to %s", inet_ntoa(sa.sin_addr));
}

/*
 * Model token the image must name: the slave's own DeviceType (IGD
 * ModelName, G1615 fttr sub_1BAD8), e.g. "G1615" out of "ZXHN G1615",
 * else the configured upgrade_model. The header cannot tell a CMCC image
 * from a UNI one; matching the variant is left to the user.
 */
static void slave_model(const struct rp_slave *s, char *out, size_t cap)
{
	const char *dt = s ? jstr(s->br0, "DeviceType") : NULL;
	const char *tok = NULL, *p;

	snprintf(out, cap, "%s", cfg.upgrade_model);
	if (!dt || !*dt)
		return;
	for (p = dt; *p; ) {
		const char *e = p;
		bool digit = false;

		while (*e && *e != ' ') {
			if (*e >= '0' && *e <= '9')
				digit = true;
			e++;
		}
		if (digit && e - p >= 3 && !tok)
			tok = p;
		p = *e ? e + 1 : e;
	}
	if (tok) {
		size_t n = strcspn(tok, " ");

		if (n >= cap)
			n = cap - 1;
		memcpy(out, tok, n);
		out[n] = '\0';
	}
}

static int upg_start(const char *path, struct in_addr allow, const char *model)
{
	struct sockaddr_in sa;
	struct stat st;
	uint8_t hdr[0x240];
	unsigned char rnd[16];
	int fd, one = 1, i;
	FILE *f;

	if (stat(path, &st) || !S_ISREG(st.st_mode))
		return -ENOENT;
	fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return -ENOENT;
	i = (int)read(fd, hdr, sizeof(hdr));
	close(fd);
	if (i != (int)sizeof(hdr) || rp_check_stock_image(hdr, sizeof(hdr), model))
		return -EINVAL;

	upg_stop();
	f = fopen("/dev/urandom", "r");
	if (!f || fread(rnd, 1, sizeof(rnd), f) != sizeof(rnd)) {
		if (f)
			fclose(f);
		return -EIO;
	}
	fclose(f);
	for (i = 0; i < 16; i++)
		snprintf(upg.token + i * 2, 3, "%02x", rnd[i]);

	fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd < 0)
		return -EIO;
	setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	if (cfg.listen_device[0])
		setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, cfg.listen_device,
			   (socklen_t)strlen(cfg.listen_device) + 1);
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_port = htons((uint16_t)cfg.upgrade_port);
	if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) || listen(fd, 4)) {
		close(fd);
		return -EADDRINUSE;
	}
	set_nonblock(fd);
	upg.lfd.fd = fd;
	upg.lfd.cb = upg_accept_cb;
	uloop_fd_add(&upg.lfd, ULOOP_READ);
	snprintf(upg.path, sizeof(upg.path), "%s", path);
	upg.allow = allow;
	upg.size = st.st_size;
	upg.expires = time(NULL) + 1800;
	return 0;
}

/* ------------------------------------------------------------------ */
/* WAN LED follow + poll (own design for the poll)                     */

static void wan_status_cb(struct ubus_request *req, int type, struct blob_attr *msg)
{
	static const struct blobmsg_policy pol = { "up", BLOBMSG_TYPE_BOOL };
	struct blob_attr *up = NULL;
	int *res = req->priv;

	(void)type;
	blobmsg_parse(&pol, 1, &up, blob_data(msg), blob_len(msg));
	*res = up ? blobmsg_get_bool(up) : 0;
}

static void wan_timer_cb(struct uloop_timeout *t)
{
	struct rp_slave *s;
	char obj[64];
	uint32_t id;
	int up = 0;
	uint8_t led[4];

	uloop_timeout_set(t, 10000);
	if (!ubus || !cfg.push_wanled)
		return;
	snprintf(obj, sizeof(obj), "network.interface.%s", cfg.wan_interface);
	if (ubus_lookup_id(ubus, obj, &id))
		return;
	blob_buf_init(&bb, 0);
	if (ubus_invoke(ubus, id, "status", bb.head, wan_status_cb, &up, 2000))
		return;
	if (up == wan_up)
		return;
	wan_up = up;
	rp_build_wanled(led, up);
	list_for_each_entry(s, &slaves, list)
		if (s->registered && slave_supports(s, RP_EV_WANLEDSTATUS))
			send_event(s, RP_EV_WANLEDSTATUS, led, sizeof(led));
}

static void poll_timer_cb(struct uloop_timeout *t)
{
	struct rp_slave *s;

	if (cfg.poll_interval <= 0)
		return;
	uloop_timeout_set(t, cfg.poll_interval * 1000);
	list_for_each_entry(s, &slaves, list) {
		if (!s->registered || poll_pending(s))
			continue;
		if (slave_mgmt(s, NULL) == MGMT_ZSCP) {
			/* MAC only sets FSUList.Num (G1615 sub_2B7D4). */
			char mac12[13];
			const char *kv[2] = { "MAC", mac12 };

			rp_mac_fmt12(s->mac, mac12);
			if (slave_supports(s, RP_EV_ZSCP_OPEREQ))
				mgmt_call(NULL, NULL, s, MGMT_ZSCP, "GET_FSU_INFO", NULL, kv, 1, 0);
		} else if (slave_supports(s, RP_EV_MF_CMDREQ)) {
			/* Unanswered polls count towards the switch to ZSCP. */
			mgmt_call(NULL, NULL, s, MGMT_MF, "GET_SFU_INFO", NULL, NULL, 0, 0);
		}
	}
}

/* ------------------------------------------------------------------ */
/* ubus                                                                */

static void add_slave_summary(struct rp_slave *s)
{
	char mac[18], ip[INET_ADDRSTRLEN];
	time_t now = time(NULL);
	const char *keys[] = { "SN", "DeviceType", "Manufacturer", "HardwareVersion",
			       "SoftwareVersion", "UpLinkType", "DhcpName", "SupportedUniPorts" };
	const char *why;
	size_t i;

	rp_mac_fmt17(s->mac, mac);
	blobmsg_add_string(&bb, "mac", mac);
	blobmsg_add_string(&bb, "ip", inet_ntop(AF_INET, &s->ip, ip, sizeof(ip)));
	blobmsg_add_u8(&bb, "online", s->online);
	blobmsg_add_u8(&bb, "registered", s->registered);
	blobmsg_add_u32(&bb, "last_seen", s->last_seen ? (uint32_t)(now - s->last_seen) : 0);
	blobmsg_add_u32(&bb, "since", s->reg_time ? (uint32_t)(now - s->reg_time) : 0);
	blobmsg_add_u32(&bb, "clients", (uint32_t)json_object_object_length(s->sta));
	for (i = 0; i < ARRAY_SIZE(keys); i++) {
		const char *v = jstr(s->br0, keys[i]);

		if (v)
			blobmsg_add_string(&bb, keys[i], v);
	}
	blobmsg_add_u8(&bb, "mf", slave_supports(s, RP_EV_MF_CMDREQ));
	blobmsg_add_u8(&bb, "zscp", slave_supports(s, RP_EV_ZSCP_OPEREQ));
	blobmsg_add_string(&bb, "mgmt", mgmt_name(slave_mgmt(s, &why)));
	blobmsg_add_string(&bb, "mgmt_reason", why);
}

enum { A_MAC, A_CMD, A_PARAMS, A_PATH, A_AUTOREBOOT, A_EVENT, A_HEX, A_STATE,
       A_CONFIRM, __A_MAX };
static const struct blobmsg_policy arg_pol[__A_MAX] = {
	[A_MAC] = { "mac", BLOBMSG_TYPE_STRING },
	[A_CMD] = { "cmd", BLOBMSG_TYPE_STRING },
	[A_PARAMS] = { "params", BLOBMSG_TYPE_TABLE },
	[A_PATH] = { "path", BLOBMSG_TYPE_STRING },
	[A_AUTOREBOOT] = { "autoreboot", BLOBMSG_TYPE_BOOL },
	[A_EVENT] = { "event", BLOBMSG_TYPE_INT32 },
	[A_HEX] = { "hex", BLOBMSG_TYPE_STRING },
	[A_STATE] = { "state", BLOBMSG_TYPE_BOOL },
	[A_CONFIRM] = { "confirm", BLOBMSG_TYPE_STRING },
};

static struct rp_slave *arg_slave(struct blob_attr **tb)
{
	uint8_t mac[6];

	if (!tb[A_MAC] || rp_mac_parse(blobmsg_get_string(tb[A_MAC]), mac))
		return NULL;
	return slave_find(mac);
}

static int u_status(struct ubus_context *ctx, struct ubus_object *obj,
		    struct ubus_request_data *req, const char *method,
		    struct blob_attr *msg)
{
	(void)obj; (void)method; (void)msg;
	blob_buf_init(&bb, 0);
	blobmsg_add_u8(&bb, "listening", listen_fd.fd >= 0);
	blobmsg_add_string(&bb, "device", cfg.listen_device);
	blobmsg_add_u32(&bb, "port", (uint32_t)cfg.listen_port);
	blobmsg_add_u32(&bb, "slaves", (uint32_t)n_slaves);
	blobmsg_add_u32(&bb, "sessions", (uint32_t)n_conns);
	blobmsg_add_u32(&bb, "frames_in", (uint32_t)stat_frames_in);
	blobmsg_add_u32(&bb, "frames_bad", (uint32_t)stat_frames_bad);
	blobmsg_add_u32(&bb, "out_ok", (uint32_t)stat_out_ok);
	blobmsg_add_u32(&bb, "out_fail", (uint32_t)stat_out_fail);
	blobmsg_add_u8(&bb, "wan_up", wan_up > 0);
	blobmsg_add_u8(&bb, "mesh_enable", mesh_enabled());
	blobmsg_add_u8(&bb, "allow_wifi_set", cfg.allow_wifi_set);
	blobmsg_add_u8(&bb, "allow_reset", cfg.allow_reset);
	blobmsg_add_string(&bb, "mgmt_backend", mgmt_name(cfg.mgmt_backend));
	blobmsg_add_u8(&bb, "upgrade_serving", upg.lfd.fd >= 0);
	return ubus_send_reply(ctx, req, bb.head);
}

static int u_list(struct ubus_context *ctx, struct ubus_object *obj,
		  struct ubus_request_data *req, const char *method,
		  struct blob_attr *msg)
{
	struct rp_slave *s;
	void *a, *t;

	(void)obj; (void)method; (void)msg;
	blob_buf_init(&bb, 0);
	a = blobmsg_open_array(&bb, "slaves");
	list_for_each_entry(s, &slaves, list) {
		t = blobmsg_open_table(&bb, NULL);
		add_slave_summary(s);
		blobmsg_close_table(&bb, t);
	}
	blobmsg_close_array(&bb, a);
	return ubus_send_reply(ctx, req, bb.head);
}

static int u_info(struct ubus_context *ctx, struct ubus_object *obj,
		  struct ubus_request_data *req, const char *method,
		  struct blob_attr *msg)
{
	struct blob_attr *tb[__A_MAX];
	struct rp_slave *s;

	(void)obj; (void)method;
	blobmsg_parse(arg_pol, __A_MAX, tb, blob_data(msg), blob_len(msg));
	s = arg_slave(tb);
	if (!s)
		return UBUS_STATUS_NOT_FOUND;
	blob_buf_init(&bb, 0);
	add_slave_summary(s);
	blobmsg_add_u8(&bb, "mf_answered", s->mf_alive);
	blobmsg_add_u32(&bb, "mf_misses", (uint32_t)s->mf_misses);
	if (slave_region(s) >= 0)
		blobmsg_add_u32(&bb, "region_code", (uint32_t)slave_region(s));
	if (s->br0)
		blobmsg_add_json_element(&bb, "report", s->br0);
	if (s->cap_slave)
		blobmsg_add_json_element(&bb, "slave_cap", s->cap_slave);
	if (s->cap_bin)
		blobmsg_add_json_element(&bb, "binary_cmpt", s->cap_bin);
	blobmsg_add_json_element(&bb, "stations", s->sta);
	if (s->sfu_info)
		blobmsg_add_json_element(&bb, "sfu_info", s->sfu_info);
	blobmsg_add_json_element(&bb, "alarms", s->alarms);
	if (s->upgrade)
		blobmsg_add_json_element(&bb, "upgrade", s->upgrade);
	blobmsg_add_json_element(&bb, "events", s->events);
	return ubus_send_reply(ctx, req, bb.head);
}

/* Defer the ubus reply until event 32 or the timeout. */
static int mf_call(struct ubus_context *ctx, struct ubus_request_data *req,
		   struct rp_slave *s, const char *cmd, json_object *params, int tmo_s)
{
	if (!s->registered)
		return UBUS_STATUS_NO_DATA;
	if (!slave_supports(s, RP_EV_MF_CMDREQ))
		return UBUS_STATUS_NOT_SUPPORTED;
	return mgmt_call(ctx, req, s, MGMT_MF, cmd, params, NULL, 0, tmo_s);
}

/* Explain a refusal to the caller (ubus CLI prints it), then the status. */
static int mgmt_refuse(struct ubus_context *ctx, struct ubus_request_data *req,
		       struct rp_slave *s, const char *method, const char *err,
		       int status)
{
	blob_buf_init(&bb, 0);
	blobmsg_add_u8(&bb, "ok", 0);
	blobmsg_add_string(&bb, "cmd", method);
	blobmsg_add_string(&bb, "mgmt", mgmt_name(slave_mgmt(s, NULL)));
	blobmsg_add_string(&bb, "error", err);
	ubus_send_reply(ctx, req, bb.head);
	rp_log(LOG_INFO, "%s for %s refused: %s", method, s->mac_str, err);
	return status;
}

static int zscp_unsupported(struct ubus_context *ctx, struct ubus_request_data *req,
			    struct rp_slave *s, const char *method)
{
	return mgmt_refuse(ctx, req, s, method,
			   "not supported by this slave: it is managed over ZSCP, which has no such operation",
			   UBUS_STATUS_NOT_SUPPORTED);
}

/*
 * A read-only query over whichever channel manages the slave. ZSCP
 * equivalents (G1615 op table off_6AE58, see rp_proto.h):
 *   GET_SFU_INFO          -> GET_FSU_INFO (+ MAC = slave, 12 hex upper)
 *   GET_STA_INFO          -> GET_EX_STA_INFO, without MAC (MAC there is
 *                            a station filter; GET_STA_INFO itself is not
 *                            in the slave's table)
 *   GET_SFU_WIFI_INFO_ALL -> GET_FSU_WLAN_SSID_INFO (PWD dropped)
 *   GET_FU_RADIO_INFO     -> GET_FSU_WLAN_RADIO_INFO, RadioType "ALL"
 */
static int slave_query(struct ubus_context *ctx, struct ubus_request_data *req,
		       struct rp_slave *s, const char *method, const char *mf_cmd,
		       const char *zscp_cmd, bool zscp_mac, const char *zk,
		       const char *zv)
{
	const char *kv[4];
	char mac12[13];
	size_t n = 0;

	if (!s->registered)
		return UBUS_STATUS_NO_DATA;
	if (slave_mgmt(s, NULL) == MGMT_MF)
		return mf_call(ctx, req, s, mf_cmd, NULL, 0);
	if (!zscp_cmd)
		return zscp_unsupported(ctx, req, s, method);
	if (!slave_supports(s, RP_EV_ZSCP_OPEREQ))
		return mgmt_refuse(ctx, req, s, method,
				   "the slave does not list ZSCP (event 17) in its capabilities",
				   UBUS_STATUS_NOT_SUPPORTED);
	if (zscp_mac) {
		rp_mac_fmt12(s->mac, mac12);
		kv[2 * n] = "MAC";
		kv[2 * n + 1] = mac12;
		n++;
	}
	if (zk) {
		kv[2 * n] = zk;
		kv[2 * n + 1] = zv;
		n++;
	}
	return mgmt_call(ctx, req, s, MGMT_ZSCP, zscp_cmd, NULL, kv, n, 0);
}

static json_object *params_from(struct blob_attr *a)
{
	char *js;
	json_object *o;

	if (!a)
		return NULL;
	js = blobmsg_format_json(a, true);
	if (!js)
		return NULL;
	o = json_tokener_parse(js);
	free(js);
	return o;
}

/* MF commands a caller may send through "mf" (stock table G1615 0x6a1f0). */
static const char *const mf_allowed[] = {
	"GET_SFU_UPPON_INFO", "GET_SFU_LAN_PORT_LIST_INFO", "GET_SFU_INFO",
	"GET_SFU_IPTV_PORT_INFO", "GET_SFU_WIFI_INFO_ALL", "GET_FU_RADIO_INFO",
	"GET_WIFI_NEIGHBOR", "GET_STA_INFO", "GET_FU_LOCKNET_INFO",
	"GET_SEGMENT_SPEED_RESULT", "START_SEGMENT_SPEED",
	"TRIGGER_WHOLE_NET_WIFI_CHANNEL_AUTO_SELECT", "SET_FU_RADIO_INFO",
	"SET_FU_WIFI_TIMER", "SET_SFU_IPTV_PORT", "SET_FU_LOCKNET_INFO",
	"SET_SFU_REBOOT",
};

static int u_mf(struct ubus_context *ctx, struct ubus_object *obj,
		struct ubus_request_data *req, const char *method,
		struct blob_attr *msg)
{
	struct blob_attr *tb[__A_MAX];
	struct rp_slave *s;
	const char *cmd;
	json_object *params;
	size_t i;
	int ret;

	(void)obj; (void)method;
	blobmsg_parse(arg_pol, __A_MAX, tb, blob_data(msg), blob_len(msg));
	s = arg_slave(tb);
	if (!s)
		return UBUS_STATUS_NOT_FOUND;
	if (!tb[A_CMD])
		return UBUS_STATUS_INVALID_ARGUMENT;
	cmd = blobmsg_get_string(tb[A_CMD]);
	for (i = 0; i < ARRAY_SIZE(mf_allowed); i++)
		if (!strcmp(cmd, mf_allowed[i]))
			break;
	if (i == ARRAY_SIZE(mf_allowed))
		return UBUS_STATUS_PERMISSION_DENIED;
	if (s->registered && slave_mgmt(s, NULL) == MGMT_ZSCP)
		return mgmt_refuse(ctx, req, s, method,
				   "this slave is managed over ZSCP; MF requests go unanswered",
				   UBUS_STATUS_NOT_SUPPORTED);
	params = params_from(tb[A_PARAMS]);
	ret = mf_call(ctx, req, s, cmd, params, 0);
	if (params)
		json_object_put(params);
	return ret;
}

static int u_simple(struct ubus_context *ctx, struct ubus_request_data *req,
		    struct blob_attr *msg, const char *method, const char *mf_cmd,
		    const char *zscp_cmd, bool zscp_mac, const char *zk, const char *zv)
{
	struct blob_attr *tb[__A_MAX];
	struct rp_slave *s;

	blobmsg_parse(arg_pol, __A_MAX, tb, blob_data(msg), blob_len(msg));
	s = arg_slave(tb);
	if (!s)
		return UBUS_STATUS_NOT_FOUND;
	return slave_query(ctx, req, s, method, mf_cmd, zscp_cmd, zscp_mac, zk, zv);
}

/* ZSCP has no reboot: the G1615 op table holds none (zscp-spec section 3). */
static int u_reboot(struct ubus_context *ctx, struct ubus_object *obj,
		    struct ubus_request_data *req, const char *method,
		    struct blob_attr *msg)
{
	(void)obj;
	return u_simple(ctx, req, msg, method, "SET_SFU_REBOOT", NULL, false, NULL, NULL);
}

static int u_clients(struct ubus_context *ctx, struct ubus_object *obj,
		     struct ubus_request_data *req, const char *method,
		     struct blob_attr *msg)
{
	(void)obj;
	return u_simple(ctx, req, msg, method, "GET_STA_INFO", "GET_EX_STA_INFO",
			false, NULL, NULL);
}

static int u_sfu_info(struct ubus_context *ctx, struct ubus_object *obj,
		      struct ubus_request_data *req, const char *method,
		      struct blob_attr *msg)
{
	(void)obj;
	return u_simple(ctx, req, msg, method, "GET_SFU_INFO", "GET_FSU_INFO",
			true, NULL, NULL);
}

static int u_wifi(struct ubus_context *ctx, struct ubus_object *obj,
		  struct ubus_request_data *req, const char *method,
		  struct blob_attr *msg)
{
	(void)obj;
	return u_simple(ctx, req, msg, method, "GET_SFU_WIFI_INFO_ALL",
			"GET_FSU_WLAN_SSID_INFO", false, NULL, NULL);
}

static int u_radio(struct ubus_context *ctx, struct ubus_object *obj,
		   struct ubus_request_data *req, const char *method,
		   struct blob_attr *msg)
{
	(void)obj;
	return u_simple(ctx, req, msg, method, "GET_FU_RADIO_INFO",
			"GET_FSU_WLAN_RADIO_INFO", false, "RadioType", "ALL");
}

static int u_reset(struct ubus_context *ctx, struct ubus_object *obj,
		   struct ubus_request_data *req, const char *method,
		   struct blob_attr *msg)
{
	struct blob_attr *tb[__A_MAX];
	struct rp_slave *s;

	(void)obj; (void)method;
	if (!cfg.allow_reset)
		return UBUS_STATUS_PERMISSION_DENIED;
	blobmsg_parse(arg_pol, __A_MAX, tb, blob_data(msg), blob_len(msg));
	if (!tb[A_CONFIRM] || strcmp(blobmsg_get_string(tb[A_CONFIRM]), "factory-reset"))
		return UBUS_STATUS_INVALID_ARGUMENT;
	s = arg_slave(tb);
	if (!s)
		return UBUS_STATUS_NOT_FOUND;
	/* ZSCP has no factory reset (no such op in off_6AE58). */
	return slave_query(ctx, req, s, method, "SET_SFU_RECOVERY", NULL, false, NULL, NULL);
}

/*
 * ZSCP SET_FSU_WLAN_SSID_INFO (G1615 0x36bc4 / sub_3929C). Every value
 * goes as a JSON string. On success the slave saves its config to flash
 * (CmDevSave on return -4).
 */
static int set_wifi_zscp(struct ubus_context *ctx, struct ubus_request_data *req,
			 struct rp_slave *s, const char *method, json_object *params)
{
	const char *kv[2 * 8], *err;
	char num[8][24];
	size_t n = 0;

	if (!slave_supports(s, RP_EV_ZSCP_OPEREQ))
		return mgmt_refuse(ctx, req, s, method,
				   "the slave does not list ZSCP (event 17) in its capabilities",
				   UBUS_STATUS_NOT_SUPPORTED);
	if (!json_object_is_type(params, json_type_object))
		return UBUS_STATUS_INVALID_ARGUMENT;
	json_object_object_foreach(params, k, v) {
		if (n >= 8)
			return mgmt_refuse(ctx, req, s, method, "too many fields",
					   UBUS_STATUS_INVALID_ARGUMENT);
		kv[2 * n] = k;
		switch (json_object_get_type(v)) {
		case json_type_string:
			kv[2 * n + 1] = json_object_get_string(v);
			break;
		case json_type_int:
			snprintf(num[n], sizeof(num[n]), "%" PRId64, json_object_get_int64(v));
			kv[2 * n + 1] = num[n];
			break;
		case json_type_boolean:
			/* Enable is "0"/"1", SSIDAdvertisementEnabled "true"/"false". */
			if (!strcmp(k, "Enable"))
				kv[2 * n + 1] = json_object_get_boolean(v) ? "1" : "0";
			else
				kv[2 * n + 1] = json_object_get_boolean(v) ? "true" : "false";
			break;
		default:
			return mgmt_refuse(ctx, req, s, method, "values must be strings",
					   UBUS_STATUS_INVALID_ARGUMENT);
		}
		n++;
	}
	if (rp_zscp_check_ssid_set(kv, n, &err))
		return mgmt_refuse(ctx, req, s, method, err, UBUS_STATUS_INVALID_ARGUMENT);
	rp_log(LOG_NOTICE, "ZSCP SET_FSU_WLAN_SSID_INFO to %s (slave saves to flash)",
	       s->mac_str);
	return mgmt_call(ctx, req, s, MGMT_ZSCP, "SET_FSU_WLAN_SSID_INFO", NULL, kv, n, 0);
}

/*
 * Wi-Fi settings over MF SET_FU_WIFI_INFO, or ZSCP SET_FSU_WLAN_SSID_INFO
 * (fields SSIDIndex SSID ENCRYPT PWD Enable SSIDAdvertisementEnabled).
 * Stock syncs Wi-Fi over EasyMesh (multiapd); this path is a default-off
 * fallback.
 */
static int u_set_wifi(struct ubus_context *ctx, struct ubus_object *obj,
		      struct ubus_request_data *req, const char *method,
		      struct blob_attr *msg)
{
	struct blob_attr *tb[__A_MAX];
	struct rp_slave *s;
	json_object *params;
	int ret;

	(void)obj;
	if (!cfg.allow_wifi_set)
		return UBUS_STATUS_PERMISSION_DENIED;
	blobmsg_parse(arg_pol, __A_MAX, tb, blob_data(msg), blob_len(msg));
	s = arg_slave(tb);
	if (!s)
		return UBUS_STATUS_NOT_FOUND;
	if (!s->registered)
		return UBUS_STATUS_NO_DATA;
	params = params_from(tb[A_PARAMS]);
	if (!params)
		return UBUS_STATUS_INVALID_ARGUMENT;
	if (slave_mgmt(s, NULL) == MGMT_ZSCP)
		ret = set_wifi_zscp(ctx, req, s, method, params);
	else
		ret = mf_call(ctx, req, s, "SET_FU_WIFI_INFO", params, 0);
	json_object_put(params);
	return ret;
}

static int u_upgrade(struct ubus_context *ctx, struct ubus_object *obj,
		     struct ubus_request_data *req, const char *method,
		     struct blob_attr *msg)
{
	struct blob_attr *tb[__A_MAX];
	struct rp_slave *s;
	json_object *params;
	char url[300], ip[INET_ADDRSTRLEN], model[32];
	struct in_addr local;
	int ret;

	(void)obj; (void)method;
	blobmsg_parse(arg_pol, __A_MAX, tb, blob_data(msg), blob_len(msg));
	s = arg_slave(tb);
	if (!s)
		return UBUS_STATUS_NOT_FOUND;
	if (!tb[A_PATH])
		return UBUS_STATUS_INVALID_ARGUMENT;
	slave_model(s, model, sizeof(model));
	ret = upg_start(blobmsg_get_string(tb[A_PATH]), s->ip, model);
	if (ret == -EINVAL)
		return UBUS_STATUS_INVALID_ARGUMENT;
	if (ret)
		return UBUS_STATUS_UNKNOWN_ERROR;
	local = s->local;
	if (!local.s_addr && local_ipv4(cfg.listen_device, &local)) {
		upg_stop();
		return UBUS_STATUS_UNKNOWN_ERROR;
	}
	/* Stock slave takes http or ftp with a host:port (fttr_get_slave_json_ipv4). */
	snprintf(url, sizeof(url), "http://%s:%d/fw/%s.bin",
		 inet_ntop(AF_INET, &local, ip, sizeof(ip)), cfg.upgrade_port, upg.token);
	params = json_object_new_object();
	json_object_object_add(params, "UpgURL", json_object_new_string(url));
	json_object_object_add(params, "AutoReboot",
			       json_object_new_string(tb[A_AUTOREBOOT] &&
						      !blobmsg_get_bool(tb[A_AUTOREBOOT]) ? "0" : "1"));
	ret = mf_call(ctx, req, s, "SET_SFU_UPGRADE", params, 0);
	json_object_put(params);
	if (ret)
		upg_stop();
	return ret;
}

static int u_wanled(struct ubus_context *ctx, struct ubus_object *obj,
		    struct ubus_request_data *req, const char *method,
		    struct blob_attr *msg)
{
	struct blob_attr *tb[__A_MAX];
	struct rp_slave *s;
	uint8_t led[4];

	(void)ctx; (void)obj; (void)req; (void)method;
	blobmsg_parse(arg_pol, __A_MAX, tb, blob_data(msg), blob_len(msg));
	s = arg_slave(tb);
	if (!s)
		return UBUS_STATUS_NOT_FOUND;
	if (!tb[A_STATE])
		return UBUS_STATUS_INVALID_ARGUMENT;
	rp_build_wanled(led, blobmsg_get_bool(tb[A_STATE]));
	return send_event(s, RP_EV_WANLEDSTATUS, led, sizeof(led)) ?
		UBUS_STATUS_UNKNOWN_ERROR : 0;
}

static int u_resync(struct ubus_context *ctx, struct ubus_object *obj,
		    struct ubus_request_data *req, const char *method,
		    struct blob_attr *msg)
{
	struct blob_attr *tb[__A_MAX];
	struct rp_slave *s;

	(void)ctx; (void)obj; (void)req; (void)method;
	blobmsg_parse(arg_pol, __A_MAX, tb, blob_data(msg), blob_len(msg));
	s = arg_slave(tb);
	if (!s)
		return UBUS_STATUS_NOT_FOUND;
	push_registration(s);
	return 0;
}

/* Debug: raw binary event (hex body). */
static int u_push(struct ubus_context *ctx, struct ubus_object *obj,
		  struct ubus_request_data *req, const char *method,
		  struct blob_attr *msg)
{
	struct blob_attr *tb[__A_MAX];
	struct rp_slave *s;
	uint8_t *body = NULL;
	size_t blen = 0;
	uint32_t ev;
	int ret;

	(void)ctx; (void)obj; (void)req; (void)method;
	blobmsg_parse(arg_pol, __A_MAX, tb, blob_data(msg), blob_len(msg));
	s = arg_slave(tb);
	if (!s)
		return UBUS_STATUS_NOT_FOUND;
	if (!tb[A_EVENT])
		return UBUS_STATUS_INVALID_ARGUMENT;
	ev = blobmsg_get_u32(tb[A_EVENT]);
	if (tb[A_HEX]) {
		body = rp_hex_decode(blobmsg_get_string(tb[A_HEX]), &blen);
		if (!body || blen > RP_MAX_FRAME - 16) {
			free(body);
			return UBUS_STATUS_INVALID_ARGUMENT;
		}
	}
	ret = send_event(s, ev, body, blen);
	free(body);
	return ret ? UBUS_STATUS_UNKNOWN_ERROR : 0;
}

static int u_forget(struct ubus_context *ctx, struct ubus_object *obj,
		    struct ubus_request_data *req, const char *method,
		    struct blob_attr *msg);

static const struct ubus_method rp_methods[] = {
	UBUS_METHOD_NOARG("status", u_status),
	UBUS_METHOD_NOARG("list", u_list),
	UBUS_METHOD("info", u_info, arg_pol),
	UBUS_METHOD("mf", u_mf, arg_pol),
	UBUS_METHOD("sfu_info", u_sfu_info, arg_pol),
	UBUS_METHOD("clients", u_clients, arg_pol),
	UBUS_METHOD("wifi", u_wifi, arg_pol),
	UBUS_METHOD("radio", u_radio, arg_pol),
	UBUS_METHOD("reboot", u_reboot, arg_pol),
	UBUS_METHOD("reset", u_reset, arg_pol),
	UBUS_METHOD("set_wifi", u_set_wifi, arg_pol),
	UBUS_METHOD("upgrade", u_upgrade, arg_pol),
	UBUS_METHOD("wanled", u_wanled, arg_pol),
	UBUS_METHOD("resync", u_resync, arg_pol),
	UBUS_METHOD("push", u_push, arg_pol),
	UBUS_METHOD("forget", u_forget, arg_pol),
};

static struct ubus_object_type rp_obj_type = UBUS_OBJECT_TYPE("zte.roompon", rp_methods);

static struct ubus_object rp_obj = {
	.name = "zte.roompon",
	.type = &rp_obj_type,
	.methods = rp_methods,
	.n_methods = ARRAY_SIZE(rp_methods),
};

static void slave_free(struct rp_slave *s)
{
	struct rp_out *o, *tmp;
	struct rp_mf *m, *mt;

	list_for_each_entry_safe(m, mt, &mf_pending, list)
		if (!memcmp(m->mac, s->mac, 6))
			mf_finish(m, NULL, "forgotten");
	list_for_each_entry_safe(o, tmp, &s->outq, list) {
		list_del(&o->list);
		out_free(o);
	}
	if (s->active)
		out_free(s->active);
	uloop_timeout_cancel(&s->reg_timer);
	jset(&s->cap_slave, NULL);
	jset(&s->cap_bin, NULL);
	jset(&s->br0, NULL);
	jset(&s->sta, NULL);
	jset(&s->sfu_info, NULL);
	jset(&s->alarms, NULL);
	jset(&s->upgrade, NULL);
	jset(&s->events, NULL);
	list_del(&s->list);
	n_slaves--;
	free(s);
}

static int u_forget(struct ubus_context *ctx, struct ubus_object *obj,
		    struct ubus_request_data *req, const char *method,
		    struct blob_attr *msg)
{
	struct blob_attr *tb[__A_MAX];
	struct rp_slave *s;

	(void)ctx; (void)obj; (void)req; (void)method;
	blobmsg_parse(arg_pol, __A_MAX, tb, blob_data(msg), blob_len(msg));
	s = arg_slave(tb);
	if (!s)
		return UBUS_STATUS_NOT_FOUND;
	slave_free(s);
	state_save();
	return 0;
}

static void ubus_connect_cb(struct uloop_timeout *t)
{
	ubus = ubus_connect(ubus_path);
	if (!ubus) {
		uloop_timeout_set(t, 2000);
		return;
	}
	ubus_add_uloop(ubus);
	if (ubus_add_object(ubus, &rp_obj))
		rp_log(LOG_ERR, "ubus_add_object failed");
	rp_log(LOG_INFO, "ubus connected");
}

/* ------------------------------------------------------------------ */
/* config                                                              */

static const char *uopt(struct uci_section *s, const char *name, const char *def)
{
	const char *v = s ? uci_lookup_option_string(s->package->ctx, s, name) : NULL;

	return v ? v : def;
}

static int uint_opt(struct uci_section *s, const char *name, int def)
{
	const char *v = uopt(s, name, NULL);

	return v ? atoi(v) : def;
}

static void id_list(struct uci_section *s, const char *name, uint8_t *out,
		    size_t *n, const uint8_t *def, size_t ndef)
{
	struct uci_option *o = s ? uci_lookup_option(s->package->ctx, s, name) : NULL;
	struct uci_element *e;

	*n = 0;
	if (!o || o->type != UCI_TYPE_LIST) {
		memcpy(out, def, ndef);
		*n = ndef;
		return;
	}
	uci_foreach_element(&o->v.list, e) {
		int id = atoi(e->name);

		if (id < 0 || id >= RP_EV_MAX || !rp_event_name((unsigned int)id))
			id = rp_event_by_name(e->name);
		if (id >= 0 && *n < RP_EV_MAX)
			out[(*n)++] = (uint8_t)id;
	}
}

static void load_config(void)
{
	/* Stock master: all of 0..46 that exist (fttr_get_current_cap_list). */
	static const uint8_t def_cap[] = {
		0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18,
		19, 20, 21, 22, 23, 30, 31, 32, 33, 34, 35, 36, 37,
	};
	struct uci_context *u = uci_alloc_context();
	struct uci_package *pkg = NULL;
	struct uci_section *sec = NULL;
	struct uci_element *e;
	struct uci_option *o;
	const char *v;
	size_t i;

	for (i = 0; i < cfg.n_extra; i++)
		free(cfg.extra[i].body);
	memset(&cfg, 0, sizeof(cfg));
	if (u && !uci_load(u, cfg_path, &pkg)) {
		uci_foreach_element(&pkg->sections, e) {
			struct uci_section *x = uci_to_section(e);

			if (!strcmp(x->type, "roompon")) {
				sec = x;
				break;
			}
		}
	}
	snprintf(cfg.listen_device, sizeof(cfg.listen_device), "%s",
		 uopt(sec, "listen_device", "br-lan"));
	cfg.listen_port = uint_opt(sec, "listen_port", RP_PORT_MASTER);
	cfg.slave_port = uint_opt(sec, "slave_port", RP_PORT_SLAVE);
	cfg.debug = uint_opt(sec, "debug", 0);
	v = uopt(sec, "mesh_enable", "auto");
	cfg.mesh_enable = !strcmp(v, "auto") ? -1 : (atoi(v) ? 1 : 0);
	cfg.push_meshcfg = uint_opt(sec, "push_meshcfg", 1);
	cfg.push_wanled = uint_opt(sec, "push_wanled", 1);
	cfg.push_ouisn = uint_opt(sec, "push_ouisn", 1);
	cfg.push_linkinfo = uint_opt(sec, "push_linkinfo", 1);
	snprintf(cfg.oui, sizeof(cfg.oui), "%s", uopt(sec, "oui", ""));
	snprintf(cfg.sn, sizeof(cfg.sn), "%s", uopt(sec, "sn", ""));
	snprintf(cfg.wan_interface, sizeof(cfg.wan_interface), "%s",
		 uopt(sec, "wan_interface", "wan"));
	cfg.poll_interval = uint_opt(sec, "poll_interval", 60);
	cfg.mf_timeout = uint_opt(sec, "mf_timeout", 10);
	if (cfg.mf_timeout < 2 || cfg.mf_timeout > 120)
		cfg.mf_timeout = 10;
	v = uopt(sec, "mgmt_backend", "auto");
	cfg.mgmt_backend = !strcmp(v, "mf") ? MGMT_MF :
			   !strcmp(v, "zscp") ? MGMT_ZSCP : MGMT_AUTO;
	/* Stock master: ZSCP answer timeout > 7 s (mqttd zscp_resp_timeout_proc). */
	cfg.zscp_timeout = uint_opt(sec, "zscp_timeout", 10);
	if (cfg.zscp_timeout < 8 || cfg.zscp_timeout > 120)
		cfg.zscp_timeout = 10;
	cfg.mf_fallback = uint_opt(sec, "mf_fallback", 2);
	if (cfg.mf_fallback < 1 || cfg.mf_fallback > 100)
		cfg.mf_fallback = 2;
	cfg.out_read_ms = uint_opt(sec, "out_read_ms", 1500);
	if (cfg.out_read_ms < 100 || cfg.out_read_ms > 10000)
		cfg.out_read_ms = 1500;
	cfg.allow_wifi_set = uint_opt(sec, "allow_wifi_set", 0);
	cfg.allow_reset = uint_opt(sec, "allow_reset", 0);
	cfg.upgrade_port = uint_opt(sec, "upgrade_port", 23080);
	snprintf(cfg.upgrade_model, sizeof(cfg.upgrade_model), "%s",
		 uopt(sec, "upgrade_model", "G1615"));
	id_list(sec, "master_cap", cfg.master_cap, &cfg.n_master_cap, def_cap, sizeof(def_cap));
	id_list(sec, "binary_cmpt", cfg.binary_cmpt, &cfg.n_binary_cmpt,
		rp_binary_cmpt_default, rp_binary_cmpt_default_len);

	o = sec ? uci_lookup_option(u, sec, "extra_push") : NULL;
	if (o && o->type == UCI_TYPE_LIST) {
		uci_foreach_element(&o->v.list, e) {
			const char *colon = strchr(e->name, ':');
			struct rp_push *p;

			if (!colon || cfg.n_extra >= RP_MAX_PUSHES)
				continue;
			p = &cfg.extra[cfg.n_extra];
			p->event = (uint32_t)atoi(e->name);
			p->body = rp_hex_decode(colon + 1, &p->len);
			if (p->body)
				cfg.n_extra++;
		}
	}
	if (u)
		uci_free_context(u);
}

/* ------------------------------------------------------------------ */

int main(int argc, char **argv)
{
	int ch, fg = 0;

	while ((ch = getopt(argc, argv, "c:s:S:f")) != -1) {
		switch (ch) {
		case 'c':
			cfg_path = optarg;
			break;
		case 's':
			ubus_path = optarg;
			break;
		case 'S':
			state_path = optarg;
			break;
		case 'f':
			fg = 1;
			break;
		default:
			fprintf(stderr, "usage: %s [-c uci-config] [-s ubus-socket] [-S state-file] [-f]\n",
				argv[0]);
			return 1;
		}
	}
	openlog("zte-roompond", fg ? LOG_PERROR | LOG_PID : LOG_PID, LOG_DAEMON);
	load_config();
	signal(SIGPIPE, SIG_IGN);
	/* uloop handles SIGINT/SIGTERM and reaps the upgrade server children. */
	uloop_init();
	if (open_listener())
		return 1;
	state_load();
	ubus_retry.cb = ubus_connect_cb;
	ubus_connect_cb(&ubus_retry);
	wan_timer.cb = wan_timer_cb;
	uloop_timeout_set(&wan_timer, 1000);
	poll_timer.cb = poll_timer_cb;
	if (cfg.poll_interval > 0)
		uloop_timeout_set(&poll_timer, cfg.poll_interval * 1000);
	uloop_run();
	upg_stop();
	while (!list_empty(&slaves))
		slave_free(list_first_entry(&slaves, struct rp_slave, list));
	while (!list_empty(&conns))
		conn_close(list_first_entry(&conns, struct rp_conn, list));
	if (ubus)
		ubus_free(ubus);
	uloop_done();
	return 0;
}
