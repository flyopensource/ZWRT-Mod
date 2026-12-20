// SPDX-License-Identifier: GPL-2.0-only
/*
 * Test helper for mock_slave.py: publishes network.interface with a dump
 * method answering the JSON in <file>, re-read on every call, so the mock
 * can drive zte-roompond's WAN auto-detect. Build (native):
 *   cc -Wall -Wextra -Werror fake_netifd.c -lubus -lubox -lblobmsg_json -o fake_netifd
 * Usage: fake_netifd -s <ubus socket> <file>
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <libubox/blobmsg_json.h>
#include <libubox/uloop.h>
#include <libubus.h>

static const char *path;
static struct blob_buf b;

static int dump(struct ubus_context *ctx, struct ubus_object *obj,
		struct ubus_request_data *req, const char *method,
		struct blob_attr *msg)
{
	char buf[65536];
	size_t n = 0;
	FILE *f;

	(void)obj;
	(void)method;
	(void)msg;
	f = fopen(path, "r");
	if (f) {
		n = fread(buf, 1, sizeof(buf) - 1, f);
		fclose(f);
	}
	buf[n] = '\0';
	blob_buf_init(&b, 0);
	if (!n || !blobmsg_add_json_from_string(&b, buf))
		return UBUS_STATUS_UNKNOWN_ERROR;
	return ubus_send_reply(ctx, req, b.head);
}

static const struct ubus_method methods[] = {
	{ .name = "dump", .handler = dump },
};

static struct ubus_object_type type =
	UBUS_OBJECT_TYPE("network.interface", methods);

static struct ubus_object obj = {
	.name = "network.interface",
	.type = &type,
	.methods = methods,
	.n_methods = 1,
};

int main(int argc, char **argv)
{
	struct ubus_context *ctx;
	const char *sock = NULL;
	int c;

	while ((c = getopt(argc, argv, "s:")) != -1)
		if (c == 's')
			sock = optarg;
	if (optind >= argc) {
		fprintf(stderr, "usage: %s -s <socket> <file>\n", argv[0]);
		return 2;
	}
	path = argv[optind];
	uloop_init();
	ctx = ubus_connect(sock);
	if (!ctx || ubus_add_object(ctx, &obj)) {
		fprintf(stderr, "fake_netifd: ubus failed\n");
		return 1;
	}
	ubus_add_uloop(ctx);
	uloop_run();
	ubus_free(ctx);
	return 0;
}
