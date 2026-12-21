/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * zmesh_mod_abi.h — Hybrid Module ABI for zmeshd-ir
 *
 * Supports:
 *  1. Compile-time builtin registration (zero overhead for small-flash targets)
 *  2. Runtime dlopen() loading of shared modules in /usr/lib/zmesh/modules (zmeshd only;
 *     zmesh-agent is always built with -DZMESH_STATIC_ONLY)
 *  3. Declarative JSON device profiles in /usr/share/zmesh/profiles
 */
#ifndef ZMESH_MOD_ABI_H
#define ZMESH_MOD_ABI_H

#include <poll.h>
#include <string.h>

#include "zmesh_ir.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * 2 (ZWRT-Mod): zmesh_proto_ops grew ipc_call / fill_pollfds / on_pollfds,
 * which zmeshd reads out of the module, and zmesh_mod_host_api grew the
 * controller AP policy, peer_admitted and daemon state fields after the
 * split-band set: an ABI-1 module has none of them.
 */
#define ZMESH_MOD_ABI_VERSION   2U
#define ZMESH_MOD_ENTRY_SYMBOL  "zmesh_mod_get_desc"

typedef enum {
	ZMESH_MOD_KIND_PROTOCOL = 1,
	ZMESH_MOD_KIND_EXT_HUB  = 2
} zmesh_mod_kind_t;

#define ZMESH_MOD_CAP_EASYMESH     (1U << 0)
#define ZMESH_MOD_CAP_OEM_VENDOR   (1U << 1)
#define ZMESH_MOD_CAP_ROAM_BTM     (1U << 2)
#define ZMESH_MOD_CAP_OTA          (1U << 3)
#define ZMESH_MOD_CAP_ZMESH_EXT    (1U << 4)
#define ZMESH_MOD_CAP_EXPERIMENTAL (1U << 5)
#define ZMESH_MOD_CAP_AGENTLESS_L3 (1U << 6)

struct zmesh_node_cred {
	char     host[128];     /* IPv4 address or "unix:/path/to/sock" */
	uint16_t port;          /* Default 80 for owrt_ubus, 7788 for aimesh */
	char     username[32];  /* Default "root" */
	char     password[65];  /* RPCD / admin password */
	bool     has_explicit;
};

struct zmesh_rx_frame {
	uint16_t                    ethertype;
	uint8_t                     src_mac[6];
	uint8_t                     dst_mac[6];
	uint8_t                     oui[3];
	bool                        has_oui;
	uint16_t                    msg_type;
	const uint8_t              *payload;
	size_t                      payload_len;
	const struct zmesh_tlv_index *tlvs;
};

struct zmesh_tx_frame {
	uint16_t ethertype;
	uint8_t  dst_mac[6];
	uint8_t  buf[1536];
	size_t   len;
};

/*
 * Vendor-agnostic host callback interface passed to stateful/encrypted protocol
 * modules. Allows modules to send L2/fragmented 1905 frames, update Canonical
 * Node IR, and report per-node clients without leaking daemon internals or
 * hardcoding vendor logic in zmeshd core.
 */
struct zmesh_mod_host_api {
	uint8_t  local_al_mac[6];
	char     ssid[33];
	char     passphrase[65];
	uint8_t  akm_mask;          /* bit0=WPA2-PSK, bit1=SAE/WPA3, bit2=OPEN */
	char     local_ip[46];
	uint64_t now_ms;
	bool     pairing_open;
	void    *host_ctx;

	int (*send_l2)(void *host_ctx, const uint8_t dst_mac[6], uint16_t ethertype,
		       const uint8_t *payload, size_t len);
	int (*send_cmdu_frag)(void *host_ctx, const uint8_t dst_mac[6],
			      uint16_t msg_type, uint16_t mid, uint8_t flags,
			      const uint8_t *tlv_buf, size_t tlv_len);
	struct zmesh_node_ir *(*find_or_add_node)(void *host_ctx, const uint8_t al_mac[6],
						  const char *proto_id);
	struct zmesh_node_ir *(*find_node)(void *host_ctx, const uint8_t al_mac[6]);
	void (*report_client)(void *host_ctx, const uint8_t node_al[6],
			      const struct zmesh_client_ir *cli);
	void (*prune_node_clients)(void *host_ctx, const uint8_t node_al[6],
				   uint8_t source_mask, uint64_t min_seen_ms);
	uint16_t (*next_mid)(void *host_ctx);
	bool (*get_node_cred)(void *host_ctx, const uint8_t al_mac[6],
			      const char *mgmt_ip, struct zmesh_node_cred *out);
	bool (*is_node_unbound)(void *host_ctx, const uint8_t al_mac[6]);

	char     bridge_if[32];
	bool     is_agent_role;
	/*
	 * Split-band fronthaul as configured (#386): used only when split_band
	 * is set and that band's ssid is not empty; an empty passphrase or a
	 * zero akm_mask next to a set ssid means the 2.4G one. Read 5G through
	 * zmesh_host_band_cred().
	 */
	bool     split_band;
	char     ssid_5g[33];
	char     passphrase_5g[65];
	uint8_t  akm_mask_5g;
	char     ssid_5gh[33];
	char     passphrase_5gh[65];
	uint8_t  akm_mask_5gh;

	/*
	 * Local controller AP policy, for modules that mirror it to OEM agents
	 * (ZTE ACD replies). Appended after the fields above.
	 */
	bool           is_controller;
	bool           ssid_hidden;
	bool           wifi5_compat;
	uint16_t       beacon_int_ms;
	uint8_t        acl_policy;    /* 0=off, 1=allow, 2=deny */
	uint8_t        acl_mac_cnt;
	const uint8_t (*acl_macs)[6];

	/*
	 * Whether the host lets src_mac see local policy in OEM query
	 * answers (ZTE ACD) and manage stock slaves (RoomPON): with the WSC
	 * gate, only agents it would admit (pairing window, enrolled, or
	 * learned on a trusted port). NULL = everyone.
	 */
	bool (*peer_admitted)(void *host_ctx, const uint8_t src_mac[6]);

	/*
	 * Daemon state for modules that keep their own config and state files
	 * (appended after peer_admitted). run_dir: zmeshd runtime directory
	 * (mode 0700). conf_gen: bumped on every config reload (SIGHUP), so a
	 * module rereads its own file only when it may have changed.
	 * mgmt_only: Mesh is off and zmeshd runs only for module management
	 * (no 1905 L2, no Wi-Fi). fttr_master: this unit is an FTTR master.
	 * mesh_enabled: the Mesh controller is on (false in mgmt_only).
	 */
	const char    *run_dir;
	uint32_t       conf_gen;
	bool           mgmt_only;
	bool           fttr_master;
	bool           mesh_enabled;
};

/*
 * Fronthaul a module pushes to a node radio of band (0=2.4G, 1=5G, 2=6G;
 * 6G follows 5G). Any out pointer may be NULL.
 */
static inline void zmesh_host_band_cred(const struct zmesh_mod_host_api *host,
					uint8_t band, const char **ssid,
					const char **passphrase, uint8_t *akm_mask)
{
	bool hi = (host && host->split_band && band >= 1U &&
		   host->ssid_5g[0] != '\0');

	if (ssid)
		*ssid = !host ? "" : (hi ? host->ssid_5g : host->ssid);
	/* An empty 5G passphrase or zero 5G AKM takes the 2.4G one (as #386) */
	if (passphrase)
		*passphrase = !host ? "" :
			      ((hi && host->passphrase_5g[0]) ? host->passphrase_5g : host->passphrase);
	if (akm_mask)
		*akm_mask = !host ? 0U :
			    ((hi && host->akm_mask_5g != 0U) ? host->akm_mask_5g : host->akm_mask);
	/* An open 5G never inherits the 2.4G passphrase (as #386) */
	if (passphrase && hi &&
	    ((host->akm_mask_5g != 0U ? host->akm_mask_5g : host->akm_mask) & 0x04U) != 0U)
		*passphrase = "";
}

/* True when 5G is pushed with other credentials than 2.4G. */
static inline bool zmesh_host_5g_differs(const struct zmesh_mod_host_api *host)
{
	const char *s5, *k5;
	uint8_t a5;

	if (!host || !host->split_band || host->ssid_5g[0] == '\0')
		return false;
	zmesh_host_band_cred(host, 1U, &s5, &k5, &a5);
	return strcmp(s5, host->ssid) != 0 || strcmp(k5, host->passphrase) != 0 ||
	       a5 != host->akm_mask;
}

struct zmesh_proto_ops {
	/*
	 * Return match score [0..100]; 0 means this module does not handle the frame.
	 * Highest score wins in zmeshd-ir dispatch.
	 */
	int (*match_frame)(const struct zmesh_rx_frame *rx);

	/* Project wire frame into Canonical IR event (zero heap allocation). */
	zmesh_err_t (*decode_to_ir)(const struct zmesh_rx_frame *rx,
				    struct zmesh_ir_event *ev);

	/* Lower Canonical Intent-IR into vendor/standard wire frame. */
	zmesh_err_t (*lower_intent)(const struct zmesh_node_ir *target,
				    const struct zmesh_intent_ir *intent,
				    struct zmesh_tx_frame *tx_out);

	/* Lower 802.11v / OEM roaming steering request into wire frame. */
	zmesh_err_t (*lower_roam)(const struct zmesh_node_ir *target,
				  const struct zmesh_roam_req_ir *req,
				  struct zmesh_tx_frame *tx_out);

	/*
	 * Optional stateful/encrypted 1905 CMDU hook (invoked after fragment
	 * reassembly). Return >0 if fully handled, 0 to continue normal IR
	 * dispatch, or <0 on error.
	 */
	int (*on_rx_cmdu)(const struct zmesh_mod_host_api *host,
			  const uint8_t src_mac[6], uint16_t msg_type,
			  uint16_t mid, uint8_t flags,
			  const uint8_t *tlv_buf, size_t tlv_len);

	/* Optional periodic controller tick (~500ms) for telemetry polling & keepalives. */
	void (*on_tick)(const struct zmesh_mod_host_api *host,
			struct zmesh_node_ir *nodes, size_t node_count);

	/* Optional direct executor for canonical node/client actions. */
	zmesh_err_t (*exec_action)(const struct zmesh_mod_host_api *host,
				   struct zmesh_node_ir *target,
				   const struct zmesh_action_ir *act);

	/*
	 * ABI 2, all optional. ipc_call: module RPC (zmesh.mod.call). req is
	 * the whole JSON-RPC request text; the module writes one JSON value
	 * (the "result") into resp, NUL-terminated, and returns its length,
	 * or a negative zmesh_err_t. It runs in the zmeshd loop: no blocking.
	 */
	int (*ipc_call)(const struct zmesh_mod_host_api *host, const char *req,
			size_t req_len, char *resp, size_t resp_sz);

	/*
	 * Module sockets in the zmeshd poll: fill_pollfds adds up to max
	 * entries and may lower *timeout_ms to its next timer; on_pollfds gets
	 * the same entries back after every poll (also when none were ready),
	 * so it runs its due timers there. Without them, a module pumps its
	 * sockets from on_tick.
	 */
	size_t (*fill_pollfds)(struct pollfd *pfds, size_t max, int *timeout_ms);
	void (*on_pollfds)(const struct zmesh_mod_host_api *host,
			   const struct pollfd *pfds, size_t n);
};

struct zmesh_mod_desc {
	uint32_t                     abi_version;
	uint32_t                     struct_size;
	zmesh_mod_kind_t             kind;
	const char                  *id;
	const char                  *name;
	const char                  *version;
	const char                  *vendor;
	uint16_t                     ethertype;    /* 0 if multi/UDP */
	uint8_t                      oui[3];
	bool                         has_oui;
	uint32_t                     caps;
	const struct zmesh_proto_ops *proto_ops;
};

typedef const struct zmesh_mod_desc *(*zmesh_mod_get_desc_fn)(void);

/* Declarative JSON device profile (new router models without C recompilation) */
struct zmesh_device_profile {
	char            id[48];
	char            vendor[32];
	char            model[48];
	zmesh_dialect_t dialect;
	char            bridge[16];
	char            preempt_stop[128];
	char            preempt_protect[128];
	char            quirks[128];
	char            source_path[160];
	int8_t          rssi_offset_db;
};

#ifdef __cplusplus
}
#endif

#endif /* ZMESH_MOD_ABI_H */
