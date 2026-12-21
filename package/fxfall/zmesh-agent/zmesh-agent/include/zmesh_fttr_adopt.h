/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * zmesh_fttr_adopt.h — FTTR Sub-ONT 3-Layer Zero-False-Positive Auto-Adoption (Scheme A)
 *                      & Mandatory-Resident Controller-Yield Guard.
 *
 * Gate hierarchy before touching br-lan / dhcp / IP:
 *   L0 (Yield): Local node must NOT be active Mesh Controller or active FTTR Master.
 *   L1 (OMCI):  /var/run/zte-pond.sock STATUS -> olt_equipment_id starts with "ZWRT-FTTR"
 *               AND authentication_status is 1 or null (same rule as the zte-pond
 *               AUTH_STATUS hotplug variable)
 *               AND DATAPATH -> service_ready == true (implies O5).
 *   L2 (Guard): auto_adopt_fttr != '0', user_disabled != '1', auto_adopt_state != 'disabled'
 *               (read from /etc/config/zmesh, falling back to /etc/config/zte_mesh when
 *               the option is absent), and no active ISP PPPoE/VLAN WAN.
 *   L3 (Wire):  Auxiliary AF_PACKET (0x893A + BPF) probe on `pon` (without bridging `pon`)
 *               receives upstream Controller 0x0008 (AP-Autoconfig Response) or
 *               0x000A (Renew) over the optical datapath.
 *
 * Only after L0+L1+L2+L3 all pass does atomic network adoption execute with a
 * detached 45s setsid() dead-man rollback watchdog and /etc/zte-mesh-net-pending
 * confirmation gate (cleared once br-lan obtains DHCPv4 + Controller pinned).
 *
 * zmesh.global.fttr_cascade='1' lets a node that is itself an active FTTR
 * Master still adopt upstream (daisy chain); br-lan STP is then forced on.
 * SIGUSR1 (sent by /etc/hotplug.d/zte-pon/30-zmesh-agent) forces an
 * immediate evaluation instead of waiting for the 3 s poll.
 */
#ifndef ZMESH_FTTR_ADOPT_H
#define ZMESH_FTTR_ADOPT_H

#include "zmesh_agent.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
	ZMESH_FTTR_ST_IDLE          = 0, /* Not FTTR / ISP PON / waiting for O5 */
	ZMESH_FTTR_ST_YIELDED       = 1, /* Local board is active Controller or FTTR Master */
	ZMESH_FTTR_ST_BLOCKED_L2    = 2, /* L1 OK, blocked by L2 (disabled or ISP WAN active) */
	ZMESH_FTTR_ST_PROBING_L3    = 3, /* L1+L2 OK, probing `pon` with 0x893A without bridging */
	ZMESH_FTTR_ST_ADOPTING_2PC  = 4, /* `pon` bridged into br-lan; waiting DHCP + Controller confirm */
	ZMESH_FTTR_ST_ADOPTED       = 5  /* Confirmed FTTR Sub-ONT Mesh Agent */
} zmesh_fttr_state_t;

struct zmesh_fttr_l1_info {
	bool pond_reachable;
	bool is_zwrt_fttr;
	bool service_ready;
	bool pon_carrier;
	bool auth_ok;          /* authentication_status is 1 or null/absent */
	int  auth_status;      /* -1 when null/absent */
	char olt_vendor[24];
	char olt_equipment_id[32];
	char onu_sn[24];
};

struct zmesh_fttr_adopt_ctx {
	bool               enabled;
	bool               dry_run;
	bool               verbose;
	zmesh_fttr_state_t state;
	int                probe_fd;
	int                pon_ifindex;
	uint8_t            pon_mac[6];
	uint8_t            ctrl_mac[6];
	uint16_t           deadman_sec;
	uint64_t           last_eval_ms;
	uint64_t           last_probe_tx_ms;
	uint64_t           adopt_started_ms;
	uint32_t           probe_tx_cnt;
	uint32_t           probe_rx_ctrl_cnt;
	char               bridge[16];
	char               pon_ifname[16];
	char               pond_sock_path[96];
	char               root_prefix[96]; /* "" for live "/", sandbox dir for tests */
	struct zmesh_fttr_l1_info last_l1;
	char               last_reason[96];
	/* Off-stack frame buffers for -Wframe-larger-than=1536 safety */
	uint8_t            rx_raw[1600];
	uint8_t            tx_raw[1600];
};

void zmesh_fttr_adopt_init(struct zmesh_fttr_adopt_ctx *fc,
			   const char *bridge,
			   bool enabled,
			   bool dry_run,
			   bool verbose);
void zmesh_fttr_adopt_close(struct zmesh_fttr_adopt_ctx *fc);

/* Test/sandbox helpers */
void zmesh_fttr_adopt_set_paths(struct zmesh_fttr_adopt_ctx *fc,
				const char *root_prefix,
				const char *pond_sock_path);
void zmesh_fttr_adopt_attach_probe_fd(struct zmesh_fttr_adopt_ctx *fc,
				      int dgram_fd,
				      const uint8_t pon_mac[6]);

/* Individual gate evaluators (exposed for unit tests & --fttr-probe-once) */
bool zmesh_fttr_should_yield(const struct zmesh_fttr_adopt_ctx *fc,
			     char *reason_out, size_t reason_sz);
bool zmesh_fttr_check_l1(const struct zmesh_fttr_adopt_ctx *fc,
			 struct zmesh_fttr_l1_info *out);
bool zmesh_fttr_check_l2(const struct zmesh_fttr_adopt_ctx *fc,
			 char *reason_out, size_t reason_sz);
bool zmesh_fttr_is_pon_bridged(const struct zmesh_fttr_adopt_ctx *fc);
void zmesh_fttr_populate_sn(const struct zmesh_fttr_adopt_ctx *fc,
			    struct zmesh_agent_ctx *ag);

/*
 * Feed an incoming raw L2/CMDU buffer on the `pon` probe socket (called when
 * probe_fd is readable in poll(), or directly in unit tests).
 * Returns true if an upstream Controller (0x0008 / 0x000A) confirmed L3!
 */
bool zmesh_fttr_handle_probe_rx(struct zmesh_fttr_adopt_ctx *fc,
				struct zmesh_agent_ctx *ag);

/*
 * Periodic state machine tick (every ~1-3s in daemon loop).
 * Sets *need_reopen_l2 = true if `pon` was just bridged into `br-lan` and
 * the main agent L2 socket should reopen & burst onboarding.
 */
void zmesh_fttr_adopt_tick(struct zmesh_fttr_adopt_ctx *fc,
			   struct zmesh_agent_ctx *ag,
			   uint64_t now_ms,
			   bool *need_reopen_l2);

/* zmesh.global.fttr_cascade (zte_mesh fallback) == '1' */
bool zmesh_fttr_cascade_enabled(const struct zmesh_fttr_adopt_ctx *fc);

/*
 * Keep npu_pon.l2br_gpon_untagged in line with /tmp/zte-pon-fttr.state once
 * `pon` is bridged: Y only for fttr_ready + AUTH_STATUS=1 + ZWRT-FTTR*, N for
 * any other recorded state. No state file or no bridged pon: unchanged.
 * Returns 'Y', 'N' or 0 when nothing was decided.
 */
char zmesh_fttr_sync_l2br(const struct zmesh_fttr_adopt_ctx *fc);

const char *zmesh_fttr_state_name(zmesh_fttr_state_t st);
/* Strip in place every byte outside [A-Za-z0-9._:-] (OLT-provided strings) */
void zmesh_fttr_sanitize_token(char *s);
bool zmesh_fttr_cascade_enabled(const struct zmesh_fttr_adopt_ctx *fc);
/*
 * Explicit unbind of an adopted FTTR slave (shell, exposed for unit tests):
 * restore /etc/zmesh-adopt-backup, take <pon> out of <bridge>, give the LAN
 * its standalone static address and DHCP server back when it was an FTTR
 * DHCP client (WAN auto restored), pon.main.fttr_slave as before the adoption,
 * user_disabled='1', l2br_gpon_untagged N after nomaster; reloads run in the background.
 */
bool zmesh_fttr_unbind_script(const struct zmesh_fttr_adopt_ctx *fc,
			      char *buf, size_t cap);
bool zmesh_fttr_unbind(struct zmesh_fttr_adopt_ctx *fc);

#ifdef __cplusplus
}
#endif

#endif /* ZMESH_FTTR_ADOPT_H */
