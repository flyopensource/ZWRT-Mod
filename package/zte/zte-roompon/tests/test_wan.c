// SPDX-License-Identifier: GPL-2.0-only
/*
 * Host unit test for the WAN auto-detect (wan_pick) and the default master
 * CAP table of roompond.c, built with the daemon source included. Build:
 *   cc -std=gnu11 -Wall -Wextra -Werror -I../src test_wan.c ../src/rp_proto.c \
 *     -lubox -lubus -lblobmsg_json -ljson-c -luci -lz
 */
#define main roompond_main
#include "../src/roompond.c"
#undef main

static int fails;

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", \
	__FILE__, __LINE__, #c); fails++; } } while (0)

#define DR4 "\"route\":[{\"target\":\"0.0.0.0\",\"mask\":0,\"nexthop\":\"10.0.0.1\"}]"
#define DR6 "\"route\":[{\"target\":\"::\",\"mask\":0,\"nexthop\":\"fe80::1\"}]"

static int pick(const char *js, char *ifn)
{
	json_object *d = json_tokener_parse(js);
	int st;

	if (!d) {
		fprintf(stderr, "bad test JSON: %s\n", js);
		fails++;
		return -9;
	}
	st = wan_pick(d, ifn, 32);
	json_object_put(d);
	return st;
}

static void t_wan(void)
{
	char ifn[32];

	wan_last[0] = '\0';
	/* no interface array, empty dump */
	CHECK(pick("{}", ifn) == -1 && !ifn[0]);
	CHECK(pick("{\"interface\":[]}", ifn) == -1 && !ifn[0]);
	/* lan, loopback, fttr* never count, even with a default route */
	CHECK(pick("{\"interface\":["
		   "{\"interface\":\"lan\",\"proto\":\"static\",\"up\":true," DR4 "},"
		   "{\"interface\":\"loopback\",\"proto\":\"static\",\"up\":true," DR4 "},"
		   "{\"interface\":\"fttr0\",\"proto\":\"dhcp\",\"up\":true," DR4 "}]}",
		   ifn) == -1 && !ifn[0]);
	/* VPN and tunnel protos never count */
	CHECK(pick("{\"interface\":["
		   "{\"interface\":\"wg0\",\"proto\":\"wireguard\",\"up\":true," DR4 "},"
		   "{\"interface\":\"vpn0\",\"proto\":\"openvpn\",\"up\":true," DR4 "},"
		   "{\"interface\":\"gre\",\"proto\":\"gre\",\"up\":true," DR4 "},"
		   "{\"interface\":\"noproto\",\"up\":true," DR4 "}]}",
		   ifn) == -1 && !ifn[0]);
	/* candidates without a default route: down on the first, none picked */
	CHECK(pick("{\"interface\":["
		   "{\"interface\":\"iptv\",\"proto\":\"dhcp\",\"up\":true,\"route\":[]},"
		   "{\"interface\":\"guest\",\"proto\":\"static\",\"up\":true}]}",
		   ifn) == 0 && !strcmp(ifn, "iptv"));
	CHECK(!wan_last[0]);
	/* nothing picked yet (daemon restarted while the WAN is down) */
	CHECK(pick("{\"interface\":[{\"interface\":\"wan\",\"proto\":\"dhcp\",\"up\":false}]}",
		   ifn) == 0 && !strcmp(ifn, "wan"));
	CHECK(!wan_last[0]);
	/* no candidate at all: unknown */
	CHECK(pick("{\"interface\":[{\"interface\":\"lan\",\"proto\":\"static\",\"up\":true}]}",
		   ifn) == -1 && !ifn[0]);
	/* pppoe up with a default route, after a VPN with one: up on it */
	CHECK(pick("{\"interface\":["
		   "{\"interface\":\"wg0\",\"proto\":\"wireguard\",\"up\":true," DR4 "},"
		   "{\"interface\":\"wan\",\"proto\":\"pppoe\",\"up\":true," DR4 "}]}",
		   ifn) == 1 && !strcmp(ifn, "wan"));
	/* default route with a non-zero mask does not count */
	wan_last[0] = '\0';
	CHECK(pick("{\"interface\":[{\"interface\":\"wan\",\"proto\":\"dhcp\",\"up\":true,"
		   "\"route\":[{\"target\":\"0.0.0.0\",\"mask\":8}]}]}", ifn) == 0 &&
	      !strcmp(ifn, "wan"));
	/* default route but not up: not picked */
	CHECK(pick("{\"interface\":[{\"interface\":\"wan\",\"proto\":\"dhcp\",\"up\":false,"
		   DR4 "}]}", ifn) == 0 && !strcmp(ifn, "wan"));
	/* dhcpv6 with ::/0 */
	CHECK(pick("{\"interface\":[{\"interface\":\"wan6\",\"proto\":\"dhcpv6\",\"up\":true,"
		   DR6 "}]}", ifn) == 1 && !strcmp(ifn, "wan6"));
	/* static with a gateway */
	CHECK(pick("{\"interface\":[{\"interface\":\"uplink\",\"proto\":\"static\",\"up\":true,"
		   DR4 "}]}", ifn) == 1 && !strcmp(ifn, "uplink"));
	/* the picked interface loses its route: down on it */
	CHECK(pick("{\"interface\":["
		   "{\"interface\":\"wan6\",\"proto\":\"dhcpv6\",\"up\":true},"
		   "{\"interface\":\"uplink\",\"proto\":\"static\",\"up\":false}]}",
		   ifn) == 0 && !strcmp(ifn, "uplink"));
	/* ... gone from the dump: down on another candidate; no candidate left
	 * (now a VPN proto): unknown */
	CHECK(pick("{\"interface\":[{\"interface\":\"wan6\",\"proto\":\"dhcpv6\",\"up\":false}]}",
		   ifn) == 0 && !strcmp(ifn, "wan6"));
	CHECK(!strcmp(wan_last, "uplink"));
	CHECK(pick("{\"interface\":[{\"interface\":\"uplink\",\"proto\":\"wireguard\","
		   "\"up\":false}]}", ifn) == -1 && !ifn[0]);
	/* back up */
	CHECK(pick("{\"interface\":[{\"interface\":\"uplink\",\"proto\":\"static\",\"up\":true,"
		   DR4 "}]}", ifn) == 1 && !strcmp(ifn, "uplink"));
	/* another candidate comes up while the picked one is down: up on it */
	CHECK(pick("{\"interface\":["
		   "{\"interface\":\"uplink\",\"proto\":\"static\",\"up\":false},"
		   "{\"interface\":\"wan\",\"proto\":\"pppoe\",\"up\":true," DR4 "}]}",
		   ifn) == 1 && !strcmp(ifn, "wan"));
}

static void t_cap(void)
{
	size_t i;
	bool has44 = false;

	/* the default table, through load_config with no config file */
	cfg_path = "/nonexistent/zte_roompon";
	load_config();
	for (i = 0; i < cfg.n_master_cap; i++)
		if (cfg.master_cap[i] == RP_EV_ZSCP_PERF_DATA)
			has44 = true;
	CHECK(!has44);
	CHECK(cfg.n_master_cap == 32);
	CHECK(cfg.master_cap[cfg.n_master_cap - 1] == 46);
}

int main(void)
{
	t_wan();
	t_cap();
	if (fails) {
		fprintf(stderr, "%d failure(s)\n", fails);
		return 1;
	}
	printf("test_wan: all passed\n");
	return 0;
}
