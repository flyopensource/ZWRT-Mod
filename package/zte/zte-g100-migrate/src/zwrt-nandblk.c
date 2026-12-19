// SPDX-License-Identifier: GPL-2.0-only
/*
 * zwrt-nandblk - strict raw SPI-NAND helper for moving a ZTE G100P-17N3 /
 * G100S-17N3 (512 MiB NAND, ZX279133) between the stock ZTE firmware and
 * ZWRT without opening the case.
 *
 * The same static aarch64 binary runs on the stock firmware (32-bit armhf
 * userland on an aarch64 kernel), in the ZWRT RAM transit system and on ZWRT.
 *
 * Ideas from Heroicus/ZWRT-G100S-17N3 tools/g100s-17n3/mtd_erase_strict.c and
 * mtd_write_strict.c (GPL-2.0-only): per-PEB erase/write/read-back, the
 * U-Boot "nand read" bad block semantics, and a bad env PEB aborting instead
 * of shifting. Also follows our own ZWRT-G7615AV5 tools/mtd_flash.c (scan
 * bad blocks before erasing anything).
 *
 * Safety model:
 *  - Partitions are named by mtd index, but every write is converted to an
 *    absolute flash range with /sys/class/mtd/mtdN/{offset,size} and checked
 *    against fixed absolute ranges compiled in here:
 *      U-Boot env PEB  [0x00300000, 0x00340000)  env-write only
 *      data area       [0x01c00000, 0x1fc00000)  write-seq / write-phys
 *    Everything else (U-Boot body 0..0x2fffff, others, parameter tags, wlan,
 *    usercfg, dbus, the BBT in the last 4 MiB) is refused.
 *  - Only partitions with known names may be written: stock "u-boot" (env
 *    only), "kernel1", "kernel2"; ZWRT/transit "u-boot-env" (env only),
 *    "kernel", "ubi". The board must pass a layout gate first.
 *  - A write that overlaps a mounted MTD, the root= MTD, or an MTD with an
 *    attached UBI device is refused. On stock, a mounted "rootfsN" also
 *    protects the whole "kernelN".
 *  - Bad blocks are never marked (that would rewrite the BBT); a failed erase
 *    or write aborts.
 *  - All-0xFF pages are never programmed (they stay erased, so UBI/JFFS2 can
 *    write them later), only read back.
 *  - Reads compare ECCGETSTATS before and after: mtdchar returns data with
 *    uncorrectable ECC errors silently, this helper exits 3 instead.
 *
 * Exit codes: 0 ok, 1 mismatch / not found, 2 refused before anything was
 * written (flash untouched), 3 uncorrectable ECC error while reading,
 * 4 failure after the flash was changed.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <mtd/mtd-user.h>

#define PEB		0x40000u
#define FLASH_SIZE	0x20000000ull
#define ENV_ABS		0x300000ull
#define ENV_SIZE	0x20000u
#define DATA_START	0x1c00000ull
#define DATA_END	0x1fc00000ull
#define SEQ_LIMIT	0x1000000ull
#define MAXPAGE		0x40000u

#define EX_OK		0
#define EX_FAIL		1
#define EX_REFUSED	2
#define EX_ECC		3
#define EX_CHANGED	4

enum { MODE_NONE = 0, MODE_STOCK, MODE_ZWRT };

struct part {
	int idx;
	char name[64];
	uint64_t abs;
	uint64_t size;
	uint32_t es;
	uint32_t ws;
	int fd;
	int rw;
};

static const char *prog = "zwrt-nandblk";

static void msg(const char *fmt, ...)
{
	va_list ap;

	fprintf(stderr, "%s: ", prog);
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
}

static void usage(void);

static int bad_usage(void)
{
	usage();
	return EX_REFUSED;
}

/* ------------------------------------------------------------------ */
/* small utilities                                                      */

static int parse_u64(const char *s, uint64_t *out)
{
	char *end = NULL;
	unsigned long long v;

	if (!s || !*s || *s == '-')
		return -1;
	errno = 0;
	v = strtoull(s, &end, 0);
	if (errno || !end || *end)
		return -1;
	*out = v;
	return 0;
}

/* Read a small text file into buf (NUL terminated, trailing newline cut). */
static int read_text(const char *path, char *buf, size_t n)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	ssize_t r;
	size_t got = 0;

	if (fd < 0)
		return -1;
	while (got + 1 < n) {
		r = read(fd, buf + got, n - 1 - got);
		if (r < 0) {
			if (errno == EINTR)
				continue;
			close(fd);
			return -1;
		}
		if (r == 0)
			break;
		got += (size_t)r;
	}
	close(fd);
	buf[got] = 0;
	while (got && (buf[got - 1] == '\n' || buf[got - 1] == '\r'))
		buf[--got] = 0;
	return (int)got;
}

static int read_sys_u64(int idx, const char *attr, uint64_t *out)
{
	char path[128], buf[64];

	snprintf(path, sizeof(path), "/sys/class/mtd/mtd%d/%s", idx, attr);
	if (read_text(path, buf, sizeof(buf)) <= 0)
		return -1;
	return parse_u64(buf, out);
}

static int read_sys_name(int idx, char *name, size_t n)
{
	char path[128];

	snprintf(path, sizeof(path), "/sys/class/mtd/mtd%d/name", idx);
	return read_text(path, name, n) < 0 ? -1 : 0;
}

static int all_ff(const unsigned char *p, size_t n)
{
	for (size_t i = 0; i < n; i++)
		if (p[i] != 0xff)
			return 0;
	return 1;
}

static int full_pread(int fd, void *buf, size_t n, off_t off)
{
	size_t got = 0;

	while (got < n) {
		ssize_t r = pread(fd, (char *)buf + got, n - got, off + (off_t)got);

		if (r < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		if (r == 0) {
			errno = EIO;
			return -1;
		}
		got += (size_t)r;
	}
	return 0;
}

static int full_read(int fd, void *buf, size_t n)
{
	size_t got = 0;

	while (got < n) {
		ssize_t r = read(fd, (char *)buf + got, n - got);

		if (r < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		if (r == 0)
			break;
		got += (size_t)r;
	}
	return (int)got;
}

static int full_write(int fd, const void *buf, size_t n)
{
	size_t done = 0;

	while (done < n) {
		ssize_t r = write(fd, (const char *)buf + done, n - done);

		if (r < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		done += (size_t)r;
	}
	return 0;
}

static void *xmalloc(size_t n)
{
	void *p = malloc(n);

	if (!p) {
		msg("out of memory");
		exit(EX_FAIL);
	}
	return p;
}

/* A whole regular file of at most max bytes. */
static unsigned char *load_file(const char *path, size_t *len, size_t max)
{
	struct stat st;
	unsigned char *buf;
	int fd = open(path, O_RDONLY | O_CLOEXEC);

	if (fd < 0) {
		msg("cannot open %s: %s", path, strerror(errno));
		return NULL;
	}
	if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size <= 0 ||
	    (uint64_t)st.st_size > max) {
		msg("%s: not a regular file of 1..%zu bytes", path, max);
		close(fd);
		return NULL;
	}
	buf = xmalloc((size_t)st.st_size);
	if (full_read(fd, buf, (size_t)st.st_size) != (int)st.st_size) {
		msg("short read on %s", path);
		free(buf);
		close(fd);
		return NULL;
	}
	close(fd);
	*len = (size_t)st.st_size;
	return buf;
}

/* ------------------------------------------------------------------ */
/* CRC32 (zlib polynomial) and SHA-256                                  */

static uint32_t crc32_buf(const unsigned char *p, size_t n)
{
	uint32_t c = 0xffffffffu;

	for (size_t i = 0; i < n; i++) {
		c ^= p[i];
		for (int k = 0; k < 8; k++)
			c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1u)));
	}
	return c ^ 0xffffffffu;
}

struct sha256 {
	uint32_t h[8];
	uint64_t len;
	unsigned char buf[64];
	size_t fill;
};

static const uint32_t sha_k[64] = {
	0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1,
	0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3,
	0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786,
	0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
	0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
	0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
	0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
	0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
	0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a,
	0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
	0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
};

#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

static void sha256_block(struct sha256 *s, const unsigned char *p)
{
	uint32_t w[64], a, b, c, d, e, f, g, h;

	for (int i = 0; i < 16; i++)
		w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 |
		       (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
	for (int i = 16; i < 64; i++) {
		uint32_t s0 = ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3);
		uint32_t s1 = ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);

		w[i] = w[i - 16] + s0 + w[i - 7] + s1;
	}
	a = s->h[0]; b = s->h[1]; c = s->h[2]; d = s->h[3];
	e = s->h[4]; f = s->h[5]; g = s->h[6]; h = s->h[7];
	for (int i = 0; i < 64; i++) {
		uint32_t t1 = h + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) +
			      ((e & f) ^ (~e & g)) + sha_k[i] + w[i];
		uint32_t t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) +
			      ((a & b) ^ (a & c) ^ (b & c));

		h = g; g = f; f = e; e = d + t1;
		d = c; c = b; b = a; a = t1 + t2;
	}
	s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d;
	s->h[4] += e; s->h[5] += f; s->h[6] += g; s->h[7] += h;
}

static void sha256_init(struct sha256 *s)
{
	static const uint32_t iv[8] = {
		0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
		0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19
	};

	memcpy(s->h, iv, sizeof(iv));
	s->len = 0;
	s->fill = 0;
}

static void sha256_update(struct sha256 *s, const unsigned char *p, size_t n)
{
	s->len += n;
	while (n) {
		size_t take = 64 - s->fill;

		if (take > n)
			take = n;
		memcpy(s->buf + s->fill, p, take);
		s->fill += take;
		p += take;
		n -= take;
		if (s->fill == 64) {
			sha256_block(s, s->buf);
			s->fill = 0;
		}
	}
}

static void sha256_hex(struct sha256 *s, char out[65])
{
	uint64_t bits = s->len * 8;
	unsigned char pad = 0x80, zero = 0, lenb[8];

	sha256_update(s, &pad, 1);
	while (s->fill != 56)
		sha256_update(s, &zero, 1);
	for (int i = 0; i < 8; i++)
		lenb[i] = (unsigned char)(bits >> (56 - 8 * i));
	sha256_update(s, lenb, 8);
	for (int i = 0; i < 8; i++)
		snprintf(out + 8 * i, 9, "%08x", s->h[i]);
}

/* ------------------------------------------------------------------ */
/* MTD discovery                                                        */

static int idx_from_arg(const char *arg)
{
	const char *p = arg;
	char *end = NULL;
	long v;

	if (!strncmp(p, "/dev/", 5))
		p += 5;
	if (strncmp(p, "mtd", 3) || !isdigit((unsigned char)p[3]))
		return -1;
	v = strtol(p + 3, &end, 10);
	if (!end || *end || v < 0 || v > 255)
		return -1;
	return (int)v;
}

/* Index of the unique MTD named name, -1 if missing, -2 if not unique. */
static int find_by_name(const char *name)
{
	DIR *d = opendir("/sys/class/mtd");
	struct dirent *de;
	int found = -1;

	if (!d)
		return -1;
	while ((de = readdir(d))) {
		char n[64];
		int idx = idx_from_arg(de->d_name);

		if (idx < 0)
			continue;
		if (read_sys_name(idx, n, sizeof(n)))
			continue;
		if (strcmp(n, name))
			continue;
		if (found >= 0) {
			found = -2;
			break;
		}
		found = idx;
	}
	closedir(d);
	return found;
}

/* Absolute range of mtd idx from sysfs only (no device open). */
static int sys_range(int idx, uint64_t *abs, uint64_t *size)
{
	if (read_sys_u64(idx, "offset", abs) || read_sys_u64(idx, "size", size))
		return -1;
	return 0;
}

static int part_open(const char *arg, int rw, struct part *p)
{
	struct mtd_info_user mi;
	uint64_t es = 0, ws = 0;
	char dev[64];

	memset(p, 0, sizeof(*p));
	p->fd = -1;
	if (arg[0] == '@') {
		p->idx = find_by_name(arg + 1);
		if (p->idx < 0) {
			msg("no unique MTD partition named \"%s\"", arg + 1);
			return -1;
		}
	} else {
		p->idx = idx_from_arg(arg);
		if (p->idx < 0) {
			msg("bad MTD argument '%s' (use mtdN, /dev/mtdN or @name)", arg);
			return -1;
		}
	}
	if (read_sys_name(p->idx, p->name, sizeof(p->name)) ||
	    sys_range(p->idx, &p->abs, &p->size) ||
	    read_sys_u64(p->idx, "erasesize", &es)) {
		msg("mtd%d: cannot read name/offset/size/erasesize from /sys/class/mtd", p->idx);
		return -1;
	}
	if (read_sys_u64(p->idx, "writesize", &ws))
		ws = 0;
	snprintf(dev, sizeof(dev), "/dev/mtd%d", p->idx);
	p->fd = open(dev, (rw ? O_RDWR : O_RDONLY) | O_CLOEXEC);
	if (p->fd < 0) {
		msg("cannot open %s: %s", dev, strerror(errno));
		return -1;
	}
	if (ioctl(p->fd, MEMGETINFO, &mi)) {
		msg("%s: MEMGETINFO failed: %s", dev, strerror(errno));
		goto bad;
	}
	if (mi.type != MTD_NANDFLASH && mi.type != MTD_MLCNANDFLASH) {
		msg("%s: not NAND (type %u)", dev, mi.type);
		goto bad;
	}
	if ((uint64_t)mi.size != p->size || (uint64_t)mi.erasesize != es) {
		msg("%s: MEMGETINFO (size 0x%x, erasesize 0x%x) disagrees with sysfs",
		    dev, mi.size, mi.erasesize);
		goto bad;
	}
	if (mi.erasesize != PEB) {
		msg("%s: erasesize 0x%x is not 0x%x", dev, mi.erasesize, PEB);
		goto bad;
	}
	if (!mi.writesize || mi.writesize > MAXPAGE || PEB % mi.writesize ||
	    (ws && ws != mi.writesize)) {
		msg("%s: unusable writesize 0x%x", dev, mi.writesize);
		goto bad;
	}
	if (p->abs % PEB || p->size % PEB || !p->size ||
	    p->abs + p->size > FLASH_SIZE) {
		msg("%s: offset/size 0x%llx/0x%llx not PEB aligned or past 512 MiB",
		    dev, (unsigned long long)p->abs, (unsigned long long)p->size);
		goto bad;
	}
	p->es = mi.erasesize;
	p->ws = mi.writesize;
	p->rw = rw;
	return 0;
bad:
	close(p->fd);
	p->fd = -1;
	return -1;
}

/* 1 bad, 0 good, -1 error. rel is relative to the partition. */
static int is_bad(struct part *p, uint64_t rel)
{
	loff_t o = (loff_t)rel;
	int r = ioctl(p->fd, MEMGETBADBLOCK, &o);

	if (r < 0) {
		msg("mtd%d: MEMGETBADBLOCK at 0x%llx failed: %s", p->idx,
		    (unsigned long long)(p->abs + rel), strerror(errno));
		return -1;
	}
	return r > 0;
}

static int ecc_failed(struct part *p, uint32_t *failed)
{
	struct mtd_ecc_stats st;

	if (ioctl(p->fd, ECCGETSTATS, &st)) {
		msg("mtd%d: ECCGETSTATS failed: %s", p->idx, strerror(errno));
		return -1;
	}
	*failed = st.failed;
	return 0;
}

/* Read with uncorrectable-ECC detection. 0 ok, -1 I/O error, -3 ECC. */
static int ecc_read(struct part *p, void *buf, size_t n, uint64_t rel)
{
	uint32_t f0, f1;

	if (ecc_failed(p, &f0))
		return -1;
	if (full_pread(p->fd, buf, n, (off_t)rel)) {
		msg("mtd%d: read at 0x%llx failed: %s", p->idx,
		    (unsigned long long)(p->abs + rel), strerror(errno));
		return -1;
	}
	if (ecc_failed(p, &f1))
		return -1;
	if (f1 != f0) {
		msg("mtd%d: uncorrectable ECC error reading 0x%llx..0x%llx", p->idx,
		    (unsigned long long)(p->abs + rel),
		    (unsigned long long)(p->abs + rel + n));
		return -3;
	}
	return 0;
}

/* ------------------------------------------------------------------ */
/* board gate and write whitelist                                       */

static int part_is(const char *name, uint64_t size, uint64_t abs)
{
	int idx = find_by_name(name);
	uint64_t a, s;

	if (idx < 0)
		return 0;
	if (read_sys_u64(idx, "size", &s))
		return 0;
	/* the master MTD ("whole flash") may have no offset attribute */
	if (read_sys_u64(idx, "offset", &a)) {
		if (strcmp(name, "whole flash"))
			return 0;
		a = 0;
	}
	return a == abs && s == size;
}

static int dt_compatible(const char *want)
{
	char buf[1024];
	int fd = open("/proc/device-tree/compatible", O_RDONLY | O_CLOEXEC);
	int n;

	if (fd < 0)
		return 0;
	n = full_read(fd, buf, sizeof(buf) - 1);
	close(fd);
	if (n <= 0)
		return 0;
	buf[n] = 0;
	for (int i = 0; i < n; i += (int)strlen(buf + i) + 1)
		if (!strcmp(buf + i, want))
			return 1;
	return 0;
}

static int board_mode(int verbose)
{
	if (find_by_name("whole flash") != -1) {
		if (part_is("whole flash", FLASH_SIZE, 0) &&
		    part_is("u-boot", 0x380000, 0))
			return MODE_STOCK;
		if (verbose)
			msg("stock layout gate failed: need \"whole flash\" 0x20000000@0 and \"u-boot\" 0x380000@0");
		return MODE_NONE;
	}
	if (dt_compatible("zte,g100s-17n3") &&
	    part_is("u-boot-env", 0x80000, ENV_ABS) &&
	    part_is("kernel", 0x1000000, DATA_START) &&
	    part_is("ubi", 0x1d000000, 0x2c00000) &&
	    find_by_name("rescue") == -1)
		return MODE_ZWRT;
	if (verbose)
		msg("board gate failed: neither the stock 512 MiB layout nor zte,g100s-17n3 with u-boot-env 0x80000@0x300000, kernel 0x1000000@0x1c00000, ubi 0x1d000000@0x2c00000 (and no rescue)");
	return MODE_NONE;
}

static const char *mode_name(int m)
{
	return m == MODE_STOCK ? "stock" : m == MODE_ZWRT ? "zwrt" : "unknown";
}

static int overlaps(uint64_t a0, uint64_t a1, uint64_t b0, uint64_t b1)
{
	return a0 < b1 && b0 < a1;
}

/* mtd index from "/dev/mtdblockN", "/dev/mtdN", "mtdN" or "mtd:name". */
static int mtd_of_source(const char *src)
{
	const char *p = src;
	char *end = NULL;
	long v;

	if (!strncmp(p, "mtd:", 4))
		return find_by_name(p + 4);
	if (!strncmp(p, "/dev/", 5))
		p += 5;
	if (!strncmp(p, "mtdblock", 8))
		p += 8;
	else if (!strncmp(p, "mtd", 3))
		p += 3;
	else
		return -1;
	if (!isdigit((unsigned char)*p))
		return -1;
	v = strtol(p, &end, 10);
	if (!end || *end || v < 0 || v > 255)
		return -1;
	return (int)v;
}

static int busy_check_one(int idx, const char *why, uint64_t a0, uint64_t a1)
{
	uint64_t b0, sz;
	char name[64] = "";

	if (idx < 0)
		return 0;
	if (sys_range(idx, &b0, &sz)) {
		msg("cannot read the range of %s mtd%d; refusing", why, idx);
		return -1;
	}
	if (overlaps(a0, a1, b0, b0 + sz)) {
		read_sys_name(idx, name, sizeof(name));
		msg("refusing: 0x%llx..0x%llx overlaps %s mtd%d \"%s\" (0x%llx..0x%llx)",
		    (unsigned long long)a0, (unsigned long long)a1, why, idx, name,
		    (unsigned long long)b0, (unsigned long long)(b0 + sz));
		return -1;
	}
	/* stock: a running rootfsN lives inside kernelN; protect all of kernelN */
	if (!read_sys_name(idx, name, sizeof(name)) && !strncmp(name, "rootfs", 6) &&
	    (name[6] == '1' || name[6] == '2') && !name[7]) {
		char kn[16];
		int k;

		snprintf(kn, sizeof(kn), "kernel%c", name[6]);
		k = find_by_name(kn);
		if (k >= 0 && !sys_range(k, &b0, &sz) && overlaps(a0, a1, b0, b0 + sz)) {
			msg("refusing: 0x%llx..0x%llx is in \"%s\", the slot of the %s \"%s\"",
			    (unsigned long long)a0, (unsigned long long)a1, kn, why, name);
			return -1;
		}
	}
	return 0;
}

/* Refuse ranges that overlap mounted / root / UBI-attached MTDs. */
static int busy_check(uint64_t a0, uint64_t a1)
{
	static char buf[65536];
	char *line, *save = NULL;
	int n;
	DIR *d;
	struct dirent *de;

	n = read_text("/proc/mounts", buf, sizeof(buf));
	if (n < 0 || n >= (int)sizeof(buf) - 2) {
		msg("cannot read all of /proc/mounts; refusing");
		return -1;
	}
	for (line = strtok_r(buf, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
		char src[256];

		if (sscanf(line, "%255s", src) != 1)
			continue;
		if (busy_check_one(mtd_of_source(src), "mounted", a0, a1))
			return -1;
	}
	n = read_text("/proc/cmdline", buf, sizeof(buf));
	if (n < 0 || n >= (int)sizeof(buf) - 2) {
		msg("cannot read /proc/cmdline; refusing");
		return -1;
	}
	for (line = strtok_r(buf, " \t", &save); line; line = strtok_r(NULL, " \t", &save)) {
		if (!strncmp(line, "root=", 5) &&
		    busy_check_one(mtd_of_source(line + 5), "root=", a0, a1))
			return -1;
		if (!strncmp(line, "ubi.mtd=", 8)) {
			char tmp[128];
			char *c;
			int idx;

			snprintf(tmp, sizeof(tmp), "%s", line + 8);
			c = strchr(tmp, ',');
			if (c)
				*c = 0;
			idx = isdigit((unsigned char)tmp[0]) ? atoi(tmp) : find_by_name(tmp);
			if (busy_check_one(idx, "ubi.mtd=", a0, a1))
				return -1;
		}
	}
	d = opendir("/sys/class/ubi");
	if (d) {
		while ((de = readdir(d))) {
			char path[300], v[32];
			uint64_t num;
			const char *q = de->d_name;

			if (strncmp(q, "ubi", 3) || !isdigit((unsigned char)q[3]))
				continue;
			for (q += 3; isdigit((unsigned char)*q); q++)
				;
			if (*q)	/* ubiX_Y volumes */
				continue;
			snprintf(path, sizeof(path), "/sys/class/ubi/%s/mtd_num", de->d_name);
			if (read_text(path, v, sizeof(v)) <= 0 || parse_u64(v, &num)) {
				closedir(d);
				msg("cannot read %s; refusing", path);
				return -1;
			}
			if (busy_check_one((int)num, "UBI-attached", a0, a1)) {
				closedir(d);
				return -1;
			}
		}
		closedir(d);
	}
	return 0;
}

enum { KIND_DATA, KIND_ENV };

static int name_allowed(int mode, const char *name, int kind)
{
	if (mode == MODE_STOCK) {
		if (kind == KIND_ENV)
			return !strcmp(name, "u-boot");
		return !strcmp(name, "kernel1") || !strcmp(name, "kernel2");
	}
	if (mode == MODE_ZWRT) {
		if (kind == KIND_ENV)
			return !strcmp(name, "u-boot-env");
		return !strcmp(name, "kernel") || !strcmp(name, "ubi");
	}
	return 0;
}

/* Full gate for a write of [rel, rel+len) on p. 0 allowed. */
static int write_gate(struct part *p, uint64_t rel, uint64_t len, int kind)
{
	int mode = board_mode(1);
	uint64_t a0 = p->abs + rel, a1 = a0 + len;

	if (mode == MODE_NONE)
		return -1;
	if (!name_allowed(mode, p->name, kind)) {
		msg("refusing: partition mtd%d \"%s\" is not writable for this operation on the %s layout",
		    p->idx, p->name, mode_name(mode));
		return -1;
	}
	if (!len || rel % PEB || len % PEB || rel + len > p->size || a1 < a0) {
		msg("refusing: range 0x%llx+0x%llx is not PEB aligned or past the partition",
		    (unsigned long long)rel, (unsigned long long)len);
		return -1;
	}
	if (kind == KIND_ENV) {
		if (a0 != ENV_ABS || a1 != ENV_ABS + PEB) {
			msg("refusing: env write must be exactly flash 0x300000..0x340000");
			return -1;
		}
	} else if (a0 < DATA_START || a1 > DATA_END) {
		msg("refusing: flash 0x%llx..0x%llx is outside the data area 0x1c00000..0x1fc00000",
		    (unsigned long long)a0, (unsigned long long)a1);
		return -1;
	}
	if (busy_check(a0, a1))
		return -1;
	return 0;
}

/* ------------------------------------------------------------------ */
/* erase / program / verify one PEB                                     */

static void block_signals(void)
{
	signal(SIGHUP, SIG_IGN);
	signal(SIGINT, SIG_IGN);
	signal(SIGTERM, SIG_IGN);
	signal(SIGQUIT, SIG_IGN);
	signal(SIGPIPE, SIG_IGN);
}

static int erase_peb(struct part *p, uint64_t rel)
{
	struct erase_info_user ei;

	for (int attempt = 0; attempt < 2; attempt++) {
		ei.start = (uint32_t)rel;
		ei.length = PEB;
		if (!ioctl(p->fd, MEMERASE, &ei))
			return 0;
		msg("mtd%d: erase of 0x%llx failed (attempt %d): %s", p->idx,
		    (unsigned long long)(p->abs + rel), attempt + 1, strerror(errno));
	}
	return -1;
}

/*
 * Erase the PEB at rel, program the non-0xFF pages of data[PEB] and read the
 * whole PEB back. 0 ok, -1 failure (the PEB may be erased or half written).
 */
static int program_peb(struct part *p, uint64_t rel, const unsigned char *data,
		       unsigned char *rb)
{
	int r;

	if (erase_peb(p, rel))
		return -1;
	for (uint32_t pg = 0; pg < PEB; pg += p->ws) {
		ssize_t w;

		if (all_ff(data + pg, p->ws))
			continue;
		do {
			w = pwrite(p->fd, data + pg, p->ws, (off_t)(rel + pg));
		} while (w < 0 && errno == EINTR);
		if (w != (ssize_t)p->ws) {
			msg("mtd%d: write at 0x%llx failed: %s", p->idx,
			    (unsigned long long)(p->abs + rel + pg),
			    w < 0 ? strerror(errno) : "short write");
			return -1;
		}
	}
	r = ecc_read(p, rb, PEB, rel);
	if (r)
		return -1;
	if (memcmp(rb, data, PEB)) {
		msg("mtd%d: read-back of PEB 0x%llx differs from the data written",
		    p->idx, (unsigned long long)(p->abs + rel));
		return -1;
	}
	return 0;
}

/* ------------------------------------------------------------------ */
/* commands                                                             */

static int cmd_info(int argc, char **argv)
{
	struct part p;
	uint32_t failed = 0;
	int nbad = 0, mode;

	if (argc != 1)
		return bad_usage();
	if (part_open(argv[0], 0, &p))
		return EX_FAIL;
	mode = board_mode(0);
	printf("mtd mtd%d\nname %s\noffset 0x%llx\nsize 0x%llx\nerasesize 0x%x\nwritesize 0x%x\nlayout %s\n",
	       p.idx, p.name, (unsigned long long)p.abs, (unsigned long long)p.size,
	       p.es, p.ws, mode_name(mode));
	if (!ecc_failed(&p, &failed))
		printf("ecc_failed %u\n", failed);
	for (uint64_t rel = 0; rel < p.size; rel += PEB) {
		int b = is_bad(&p, rel);

		if (b < 0)
			return EX_FAIL;
		if (b) {
			printf("bad 0x%llx\n", (unsigned long long)(p.abs + rel));
			nbad++;
		}
	}
	printf("badblocks %d\n", nbad);
	close(p.fd);
	return EX_OK;
}

/* read <mtd> <off> <len> --padbad|--skipbad [--sha256] [--allow-ecc] */
static int cmd_read(int argc, char **argv)
{
	struct part p;
	uint64_t off, len, pos, left;
	int skip = -1, sha = 0, allow_ecc = 0, ecc = 0;
	struct sha256 s;
	unsigned char *buf;
	char hex[65];

	if (argc < 4)
		return bad_usage();
	for (int i = 3; i < argc; i++) {
		if (!strcmp(argv[i], "--padbad"))
			skip = 0;
		else if (!strcmp(argv[i], "--skipbad"))
			skip = 1;
		else if (!strcmp(argv[i], "--sha256"))
			sha = 1;
		else if (!strcmp(argv[i], "--allow-ecc"))
			allow_ecc = 1;
		else
			return bad_usage();
	}
	if (skip < 0) {
		msg("read: give --padbad or --skipbad");
		return EX_REFUSED;
	}
	if (parse_u64(argv[1], &off) || parse_u64(argv[2], &len) || !len) {
		msg("read: bad offset/length");
		return EX_REFUSED;
	}
	if (part_open(argv[0], 0, &p))
		return EX_FAIL;
	if (off >= p.size || (!skip && len > p.size - off)) {
		msg("read: range past the end of mtd%d", p.idx);
		return EX_REFUSED;
	}
	buf = xmalloc(PEB);
	sha256_init(&s);
	pos = off;
	left = len;
	while (left) {
		uint64_t blk = pos - pos % PEB, chunk = blk + PEB - pos;
		int b;

		if (pos >= p.size) {
			msg("read: ran out of good blocks at the end of mtd%d (%llu bytes missing)",
			    p.idx, (unsigned long long)left);
			return EX_FAIL;
		}
		if (chunk > left)
			chunk = left;
		b = is_bad(&p, blk);
		if (b < 0)
			return EX_FAIL;
		if (b && skip) {
			pos = blk + PEB;
			continue;
		}
		if (b) {
			memset(buf, 0xff, chunk);
		} else {
			int r = ecc_read(&p, buf, chunk, pos);

			if (r == -3 && allow_ecc) {
				/* keep the (uncorrected) data, report it at the end */
				fprintf(stderr, "ecc_error 0x%llx\n",
					(unsigned long long)(p.abs + blk));
				ecc = 1;
			} else if (r == -3) {
				return EX_ECC;
			} else if (r) {
				return EX_FAIL;
			}
		}
		if (sha)
			sha256_update(&s, buf, chunk);
		else if (full_write(1, buf, chunk)) {
			msg("read: write to stdout failed: %s", strerror(errno));
			return EX_FAIL;
		}
		pos += chunk;
		left -= chunk;
	}
	if (sha) {
		sha256_hex(&s, hex);
		printf("%s\n", hex);
	}
	free(buf);
	close(p.fd);
	return ecc ? EX_ECC : EX_OK;
}

/* write-seq <mtd> <off> <file> */
static int cmd_write_seq(int argc, char **argv)
{
	struct part p;
	uint64_t off, limit, need, good = 0, rel, written = 0;
	unsigned char *img, *blk, *rb;
	size_t len;
	int nbad = 0, nblk = 0;
	struct sha256 s;
	char hex[65];

	if (argc != 3)
		return bad_usage();
	if (parse_u64(argv[1], &off)) {
		msg("write-seq: bad offset");
		return EX_REFUSED;
	}
	if (part_open(argv[0], 1, &p))
		return EX_REFUSED;
	if (off % PEB || off >= p.size) {
		msg("write-seq: offset must be PEB aligned and inside the partition");
		return EX_REFUSED;
	}
	limit = p.size - off;
	if (limit > SEQ_LIMIT)
		limit = SEQ_LIMIT;
	img = load_file(argv[2], &len, (size_t)limit);
	if (!img)
		return EX_REFUSED;
	if (write_gate(&p, off, limit, KIND_DATA))
		return EX_REFUSED;
	need = (len + PEB - 1) / PEB;
	for (rel = off; rel < off + limit; rel += PEB) {
		int b = is_bad(&p, rel);

		if (b < 0)
			return EX_REFUSED;
		if (!b)
			good++;
	}
	if (good < need) {
		msg("write-seq: only %llu good blocks in the 0x%llx window, need %llu; flash untouched",
		    (unsigned long long)good, (unsigned long long)limit,
		    (unsigned long long)need);
		return EX_REFUSED;
	}
	block_signals();
	blk = xmalloc(PEB);
	rb = xmalloc(PEB);
	for (rel = off; written < len; rel += PEB) {
		size_t take = len - written > PEB ? PEB : len - written;
		int b;

		if (rel >= off + limit) {
			msg("write-seq: window exhausted (new bad block?)");
			return EX_CHANGED;
		}
		b = is_bad(&p, rel);
		if (b < 0)
			return EX_CHANGED;
		if (b) {
			fprintf(stderr, "skip bad block 0x%llx\n", (unsigned long long)(p.abs + rel));
			nbad++;
			continue;
		}
		memset(blk, 0xff, PEB);
		memcpy(blk, img + written, take);
		if (program_peb(&p, rel, blk, rb)) {
			msg("write-seq: FAILED at flash 0x%llx; the target is half written",
			    (unsigned long long)(p.abs + rel));
			return EX_CHANGED;
		}
		written += take;
		nblk++;
	}
	/* final read-back of the whole image the way U-Boot reads it */
	sha256_init(&s);
	written = 0;
	for (rel = off; written < len; rel += PEB) {
		size_t take = len - written > PEB ? PEB : len - written;
		int b = is_bad(&p, rel);

		if (b < 0)
			return EX_CHANGED;
		if (b)
			continue;
		if (ecc_read(&p, rb, take, rel))
			return EX_CHANGED;
		if (memcmp(rb, img + written, take)) {
			msg("write-seq: final read-back differs at flash 0x%llx",
			    (unsigned long long)(p.abs + rel));
			return EX_CHANGED;
		}
		sha256_update(&s, rb, take);
		written += take;
	}
	sha256_hex(&s, hex);
	printf("OK write-seq mtd%d \"%s\" flash 0x%llx..0x%llx blocks %d skipped_bad %d bytes %zu sha256 %s\n",
	       p.idx, p.name, (unsigned long long)(p.abs + off),
	       (unsigned long long)(p.abs + rel), nblk, nbad, len, hex);
	free(img);
	free(blk);
	free(rb);
	close(p.fd);
	return EX_OK;
}

static int open_peb_file(const char *path, uint64_t *len)
{
	struct stat st;
	int fd = open(path, O_RDONLY | O_CLOEXEC);

	if (fd < 0) {
		msg("cannot open %s: %s", path, strerror(errno));
		return -1;
	}
	if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size <= 0 ||
	    (uint64_t)st.st_size % PEB) {
		msg("%s: size must be a non-zero multiple of 0x%x", path, PEB);
		close(fd);
		return -1;
	}
	*len = (uint64_t)st.st_size;
	return fd;
}

/* verify-phys <mtd> <off> <file>: 0 identical, 1 differs, 3 ECC */
static int cmd_verify_phys(int argc, char **argv)
{
	struct part p;
	uint64_t off, len;
	unsigned char *fb, *rb;
	int fd, diff = 0;

	if (argc != 3)
		return bad_usage();
	if (parse_u64(argv[1], &off) || off % PEB) {
		msg("verify-phys: offset must be PEB aligned");
		return EX_REFUSED;
	}
	if (part_open(argv[0], 0, &p))
		return EX_REFUSED;
	fd = open_peb_file(argv[2], &len);
	if (fd < 0)
		return EX_REFUSED;
	if (off + len > p.size) {
		msg("verify-phys: file runs past the end of mtd%d", p.idx);
		return EX_REFUSED;
	}
	fb = xmalloc(PEB);
	rb = xmalloc(PEB);
	for (uint64_t i = 0; i < len; i += PEB) {
		int b = is_bad(&p, off + i), r;

		if (b < 0)
			return EX_FAIL;
		if (full_read(fd, fb, PEB) != (int)PEB) {
			msg("verify-phys: short read on %s", argv[2]);
			return EX_FAIL;
		}
		if (b) {
			if (!all_ff(fb, PEB)) {
				printf("differ 0x%llx bad-block-with-data\n",
				       (unsigned long long)(p.abs + off + i));
				diff++;
			}
			continue;
		}
		r = ecc_read(&p, rb, PEB, off + i);
		if (r == -3)
			return EX_ECC;
		if (r)
			return EX_FAIL;
		if (memcmp(rb, fb, PEB)) {
			printf("differ 0x%llx\n", (unsigned long long)(p.abs + off + i));
			diff++;
		}
	}
	printf("%s verify-phys flash 0x%llx..0x%llx differing_pebs %d\n",
	       diff ? "DIFF" : "OK", (unsigned long long)(p.abs + off),
	       (unsigned long long)(p.abs + off + len), diff);
	close(fd);
	free(fb);
	free(rb);
	close(p.fd);
	return diff ? EX_FAIL : EX_OK;
}

/* write-phys <mtd> <off> <file> */
static int cmd_write_phys(int argc, char **argv)
{
	struct part p;
	uint64_t off, len;
	unsigned char *fb, *rb;
	int fd, nbad = 0, nw = 0, nff = 0;

	if (argc != 3)
		return bad_usage();
	if (parse_u64(argv[1], &off) || off % PEB) {
		msg("write-phys: offset must be PEB aligned");
		return EX_REFUSED;
	}
	if (part_open(argv[0], 1, &p))
		return EX_REFUSED;
	fd = open_peb_file(argv[2], &len);
	if (fd < 0)
		return EX_REFUSED;
	if (off + len > p.size) {
		msg("write-phys: file runs past the end of mtd%d", p.idx);
		return EX_REFUSED;
	}
	if (write_gate(&p, off, len, KIND_DATA))
		return EX_REFUSED;
	fb = xmalloc(PEB);
	rb = xmalloc(PEB);
	/* pre-check: every current bad block must be a 0xFF placeholder */
	for (uint64_t i = 0; i < len; i += PEB) {
		int b = is_bad(&p, off + i);

		if (b < 0)
			return EX_REFUSED;
		if (!b)
			continue;
		if (pread(fd, fb, PEB, (off_t)i) != (ssize_t)PEB) {
			msg("write-phys: short read on %s", argv[2]);
			return EX_REFUSED;
		}
		if (!all_ff(fb, PEB)) {
			msg("write-phys: flash 0x%llx is a bad block but the file has data there; flash untouched",
			    (unsigned long long)(p.abs + off + i));
			return EX_REFUSED;
		}
	}
	block_signals();
	for (uint64_t i = 0; i < len; i += PEB) {
		int b = is_bad(&p, off + i);

		if (b < 0)
			return EX_CHANGED;
		if (pread(fd, fb, PEB, (off_t)i) != (ssize_t)PEB) {
			msg("write-phys: short read on %s", argv[2]);
			return EX_CHANGED;
		}
		if (b) {
			if (!all_ff(fb, PEB)) {
				msg("write-phys: new bad block at 0x%llx holds data in the file",
				    (unsigned long long)(p.abs + off + i));
				return EX_CHANGED;
			}
			fprintf(stderr, "skip bad block 0x%llx (0xFF placeholder)\n",
				(unsigned long long)(p.abs + off + i));
			nbad++;
			continue;
		}
		if (program_peb(&p, off + i, fb, rb)) {
			msg("write-phys: FAILED at flash 0x%llx", (unsigned long long)(p.abs + off + i));
			return EX_CHANGED;
		}
		if (all_ff(fb, PEB))
			nff++;
		else
			nw++;
	}
	printf("OK write-phys mtd%d \"%s\" flash 0x%llx..0x%llx data_pebs %d erased_pebs %d skipped_bad %d\n",
	       p.idx, p.name, (unsigned long long)(p.abs + off),
	       (unsigned long long)(p.abs + off + len), nw, nff, nbad);
	close(fd);
	free(fb);
	free(rb);
	close(p.fd);
	return EX_OK;
}

/* ------------------------------------------------------------------ */
/* U-Boot env                                                           */

static int env_crc_ok(const unsigned char *e)
{
	uint32_t stored = (uint32_t)e[0] | (uint32_t)e[1] << 8 |
			  (uint32_t)e[2] << 16 | (uint32_t)e[3] << 24;

	return stored == crc32_buf(e + 4, ENV_SIZE - 4);
}

/* Walk "k=v\0" entries; cb returns nonzero to stop. Returns count or -1. */
static int env_walk(const unsigned char *e, int (*cb)(const char *, void *), void *arg)
{
	size_t i = 4;
	int n = 0;

	while (i < ENV_SIZE && e[i]) {
		const char *ent = (const char *)e + i;
		size_t l = strnlen(ent, ENV_SIZE - i);

		if (i + l >= ENV_SIZE)
			return -1;
		n++;
		if (cb && cb(ent, arg))
			return n;
		i += l + 1;
	}
	return i < ENV_SIZE ? n : -1;
}

/* Load an env either from a file (1 arg) or from flash (mtd off). */
static int env_load(char **argv, int nargs, unsigned char *e)
{
	if (nargs == 1) {
		size_t len;
		unsigned char *f = load_file(argv[0], &len, ENV_SIZE);

		if (!f)
			return EX_REFUSED;
		if (len != ENV_SIZE) {
			msg("%s: env must be 0x%x bytes", argv[0], ENV_SIZE);
			free(f);
			return EX_REFUSED;
		}
		memcpy(e, f, ENV_SIZE);
		free(f);
		return EX_OK;
	} else {
		struct part p;
		uint64_t off;
		int b, r;

		if (parse_u64(argv[1], &off) || off % PEB)
			return EX_REFUSED;
		if (part_open(argv[0], 0, &p))
			return EX_FAIL;
		if (p.abs + off != ENV_ABS) {
			msg("env is at flash 0x300000, not 0x%llx", (unsigned long long)(p.abs + off));
			return EX_REFUSED;
		}
		b = is_bad(&p, off);
		if (b) {
			if (b > 0)
				msg("env PEB 0x300000 is a bad block");
			return EX_FAIL;
		}
		r = ecc_read(&p, e, ENV_SIZE, off);
		close(p.fd);
		return r == -3 ? EX_ECC : r ? EX_FAIL : EX_OK;
	}
}

static int cb_print_name(const char *ent, void *arg)
{
	const char *eq = strchr(ent, '=');

	(void)arg;
	if (eq)
		printf("%.*s\n", (int)(eq - ent), ent);
	return 0;
}

struct getarg {
	const char *key;
	const char *val;
};

static int cb_get(const char *ent, void *arg)
{
	struct getarg *g = arg;
	size_t kl = strlen(g->key);

	if (!strncmp(ent, g->key, kl) && ent[kl] == '=') {
		g->val = ent + kl + 1;
		return 1;
	}
	return 0;
}

/* env-check <file> | <mtd> <off> [--names] */
static int cmd_env_check(int argc, char **argv)
{
	unsigned char *e = xmalloc(ENV_SIZE);
	int names = 0, n, r;
	struct sha256 s;
	char hex[65];

	if (argc >= 2 && !strcmp(argv[argc - 1], "--names")) {
		names = 1;
		argc--;
	}
	if (argc != 1 && argc != 2)
		return bad_usage();
	r = env_load(argv, argc, e);
	if (r)
		return r;
	if (!env_crc_ok(e)) {
		msg("env CRC mismatch");
		return EX_FAIL;
	}
	n = env_walk(e, names ? cb_print_name : NULL, NULL);
	if (n < 0) {
		msg("env is not terminated");
		return EX_FAIL;
	}
	sha256_init(&s);
	sha256_update(&s, e, ENV_SIZE);
	sha256_hex(&s, hex);
	printf("OK env crc vars %d sha256 %s\n", n, hex);
	free(e);
	return EX_OK;
}

/* env-get <file> <key> | <mtd> <off> <key> */
static int cmd_env_get(int argc, char **argv)
{
	unsigned char *e = xmalloc(ENV_SIZE);
	struct getarg g = { 0 };
	int r;

	if (argc != 2 && argc != 3)
		return bad_usage();
	r = env_load(argv, argc - 1, e);
	if (r)
		return r;
	if (!env_crc_ok(e) || env_walk(e, NULL, NULL) < 0) {
		msg("env CRC mismatch");
		return EX_FAIL;
	}
	g.key = argv[argc - 1];
	env_walk(e, cb_get, &g);
	if (!g.val)
		return EX_FAIL;
	printf("%s\n", g.val);
	free(e);
	return EX_OK;
}

/* env-write <mtd> <off> <file> --expect-cur <dump> */
static int cmd_env_write(int argc, char **argv)
{
	struct part p;
	uint64_t off;
	unsigned char *nw, *cur, *peb, *orig, *rb, *exp;
	size_t len, elen;
	int b;

	if (argc != 5 || strcmp(argv[3], "--expect-cur"))
		return bad_usage();
	if (parse_u64(argv[1], &off)) {
		msg("env-write: bad offset");
		return EX_REFUSED;
	}
	nw = load_file(argv[2], &len, ENV_SIZE);
	exp = load_file(argv[4], &elen, ENV_SIZE);
	if (!nw || !exp || len != ENV_SIZE || elen != ENV_SIZE) {
		msg("env-write: new env and --expect-cur dump must both be 0x%x bytes", ENV_SIZE);
		return EX_REFUSED;
	}
	if (!env_crc_ok(nw) || env_walk(nw, NULL, NULL) < 0) {
		msg("env-write: %s has a bad CRC; flash untouched", argv[2]);
		return EX_REFUSED;
	}
	if (part_open(argv[0], 1, &p))
		return EX_REFUSED;
	if (off % PEB || write_gate(&p, off, PEB, KIND_ENV))
		return EX_REFUSED;
	b = is_bad(&p, off);
	if (b) {
		if (b > 0)
			msg("env-write: env PEB 0x300000 is a bad block; refusing (no skipping, no shifting)");
		return EX_REFUSED;
	}
	cur = xmalloc(PEB);
	peb = xmalloc(PEB);
	orig = xmalloc(PEB);
	rb = xmalloc(PEB);
	if (ecc_read(&p, cur, PEB, off)) {
		msg("env-write: cannot read the current env PEB cleanly; flash untouched");
		return EX_REFUSED;
	}
	if (memcmp(cur, exp, ENV_SIZE)) {
		msg("env-write: the env on flash is not the expected one (--expect-cur); flash untouched");
		return EX_REFUSED;
	}
	memcpy(orig, cur, PEB);
	memcpy(peb, nw, ENV_SIZE);
	memcpy(peb + ENV_SIZE, cur + ENV_SIZE, PEB - ENV_SIZE);
	if (!memcmp(peb, cur, PEB)) {
		printf("OK env-write: flash already holds this env\n");
		return EX_OK;
	}
	block_signals();
	for (int attempt = 1; attempt <= 2; attempt++) {
		if (!program_peb(&p, off, peb, rb) && env_crc_ok(rb)) {
			printf("OK env-write flash 0x300000 (attempt %d)\n", attempt);
			close(p.fd);
			return EX_OK;
		}
		msg("env-write: attempt %d failed", attempt);
	}
	msg("env-write: could not write the new env; putting the old PEB back");
	if (!program_peb(&p, off, orig, rb)) {
		msg("env-write: the OLD env is back on flash; nothing changed");
		return EX_CHANGED;
	}
	msg("env-write: !!! the env PEB is damaged. Do NOT power off or reboot; keep this shell and ask for help.");
	return EX_CHANGED;
}

/* ------------------------------------------------------------------ */
/* FIT check                                                            */

#define FDT_MAGIC	0xd00dfeedu
#define FDT_BEGIN_NODE	1
#define FDT_END_NODE	2
#define FDT_PROP	3
#define FDT_NOP		4
#define FDT_END		9

static uint32_t be32(const unsigned char *p)
{
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

struct fdt {
	const unsigned char *b;
	size_t len;
	uint32_t st_off, st_len, str_off, str_len;
};

static int fdt_open(struct fdt *f, const unsigned char *b, size_t len)
{
	uint32_t total;

	if (len < 40 || be32(b) != FDT_MAGIC)
		return -1;
	total = be32(b + 4);
	f->b = b;
	f->len = total;
	f->st_off = be32(b + 8);
	f->str_off = be32(b + 12);
	f->str_len = be32(b + 32);
	f->st_len = be32(b + 36);
	if (total > len || total < 40 || f->st_off > total || f->st_len > total - f->st_off ||
	    f->str_off > total || f->str_len > total - f->str_off)
		return -1;
	return 0;
}

/*
 * Walk the structure block. cb(depth, path-of-node-names, propname, data, len)
 * is called for every property; path is "a/b/c" (root is "").
 */
typedef int (*fdt_cb)(int depth, const char *path, const char *prop,
		      const unsigned char *data, uint32_t len, void *arg);

static int fdt_walk(const struct fdt *f, fdt_cb cb, void *arg)
{
	char path[512] = "";
	size_t plen[32];
	int depth = 0;
	uint32_t pos = f->st_off, end = f->st_off + f->st_len;

	while (pos + 4 <= end) {
		uint32_t tok = be32(f->b + pos);

		pos += 4;
		switch (tok) {
		case FDT_BEGIN_NODE: {
			const char *name = (const char *)f->b + pos;
			size_t nl = strnlen(name, end - pos);
			size_t cur = strlen(path);

			if (pos + nl >= end || depth >= 31)
				return -1;
			plen[depth++] = cur;
			if (depth > 1) {
				if (cur + nl + 2 > sizeof(path))
					return -1;
				if (cur)
					path[cur++] = '/';
				memcpy(path + cur, name, nl);
				path[cur + nl] = 0;
			}
			pos += (uint32_t)((nl + 1 + 3) & ~(size_t)3);
			break;
		}
		case FDT_END_NODE:
			if (!depth)
				return -1;
			path[plen[--depth]] = 0;
			break;
		case FDT_PROP: {
			uint32_t l, no;
			const char *pn;

			if (pos + 8 > end)
				return -1;
			l = be32(f->b + pos);
			no = be32(f->b + pos + 4);
			pos += 8;
			if (l > end - pos || no >= f->str_len)
				return -1;
			pn = (const char *)f->b + f->str_off + no;
			if (strnlen(pn, f->str_len - no) == f->str_len - no)
				return -1;
			if (cb && cb(depth, path, pn, f->b + pos, l, arg))
				return 1;
			pos += (l + 3) & ~3u;
			break;
		}
		case FDT_NOP:
			break;
		case FDT_END:
			return depth ? -1 : 0;
		default:
			return -1;
		}
	}
	return -1;
}

struct fitscan {
	char images[16][64];
	int nimages;
	int have_config1;
	const unsigned char *fdt_data;
	uint32_t fdt_len;
	int64_t fdt_ext_off;
	uint32_t fdt_ext_len;
};

static int fit_cb(int depth, const char *path, const char *prop,
		  const unsigned char *data, uint32_t len, void *arg)
{
	struct fitscan *fs = arg;

	(void)depth;
	if (!strncmp(path, "images/", 7) && !strchr(path + 7, '/')) {
		const char *img = path + 7;
		int known = 0;

		for (int i = 0; i < fs->nimages; i++)
			if (!strcmp(fs->images[i], img))
				known = 1;
		if (!known && fs->nimages < 16)
			snprintf(fs->images[fs->nimages++], 64, "%s", img);
		if (!strncmp(img, "fdt", 3)) {
			if (!strcmp(prop, "data") && !fs->fdt_data) {
				fs->fdt_data = data;
				fs->fdt_len = len;
			} else if (!strcmp(prop, "data-offset") && len == 4) {
				fs->fdt_ext_off = be32(data);
			} else if (!strcmp(prop, "data-size") && len == 4) {
				fs->fdt_ext_len = be32(data);
			}
		}
	}
	if (!strncmp(path, "configurations/config-1", 23) &&
	    (path[23] == 0 || path[23] == '/'))
		fs->have_config1 = 1;
	return 0;
}

struct compscan {
	const char *want;
	const char *forbid;
	int root_has;
	int forbidden;
};

static int list_has(const unsigned char *d, uint32_t l, const char *s)
{
	for (uint32_t i = 0; i < l;) {
		const char *e = (const char *)d + i;
		size_t n = strnlen(e, l - i);

		if (n == strlen(s) && !memcmp(e, s, n))
			return 1;
		i += (uint32_t)n + 1;
	}
	return 0;
}

static int comp_cb(int depth, const char *path, const char *prop,
		   const unsigned char *data, uint32_t len, void *arg)
{
	struct compscan *cs = arg;

	if (strcmp(prop, "compatible"))
		return 0;
	if (depth == 1 && !path[0] && cs->want && list_has(data, len, cs->want))
		cs->root_has = 1;
	if (cs->forbid && list_has(data, len, cs->forbid))
		cs->forbidden = 1;
	return 0;
}

/* fit-check <file> [--max N] [--need NODE]... [--compat C] [--forbid C] */
static int cmd_fit_check(int argc, char **argv)
{
	unsigned char *b;
	size_t len;
	uint64_t max = SEQ_LIMIT;
	const char *need[8];
	int nneed = 0;
	struct fdt f, inner;
	struct fitscan fs;
	struct compscan cs = { 0 };

	if (argc < 1)
		return bad_usage();
	for (int i = 1; i < argc; i++) {
		if (i + 1 >= argc)
			return bad_usage();
		if (!strcmp(argv[i], "--max")) {
			if (parse_u64(argv[++i], &max))
				return EX_REFUSED;
		} else if (!strcmp(argv[i], "--need") && nneed < 8) {
			need[nneed++] = argv[++i];
		} else if (!strcmp(argv[i], "--compat")) {
			cs.want = argv[++i];
		} else if (!strcmp(argv[i], "--forbid")) {
			cs.forbid = argv[++i];
		} else {
			return bad_usage();
		}
	}
	b = load_file(argv[0], &len, 64u << 20);
	if (!b)
		return EX_FAIL;
	if (len > max) {
		msg("fit-check: %s is %zu bytes, more than 0x%llx", argv[0], len,
		    (unsigned long long)max);
		return EX_FAIL;
	}
	if (fdt_open(&f, b, len)) {
		msg("fit-check: %s is not a FIT/FDT image (bad magic or header)", argv[0]);
		return EX_FAIL;
	}
	memset(&fs, 0, sizeof(fs));
	fs.fdt_ext_off = -1;
	if (fdt_walk(&f, fit_cb, &fs) < 0) {
		msg("fit-check: FIT structure is corrupt");
		return EX_FAIL;
	}
	if (!fs.have_config1) {
		msg("fit-check: no /configurations/config-1");
		return EX_FAIL;
	}
	for (int i = 0; i < nneed; i++) {
		int ok = 0;

		for (int j = 0; j < fs.nimages; j++)
			if (!strcmp(fs.images[j], need[i]))
				ok = 1;
		if (!ok) {
			msg("fit-check: no /images/%s", need[i]);
			return EX_FAIL;
		}
	}
	if (!fs.fdt_data && fs.fdt_ext_off >= 0 && fs.fdt_ext_len) {
		uint64_t base = ((uint64_t)f.len + 3) & ~3ull;

		if (base + (uint64_t)fs.fdt_ext_off + fs.fdt_ext_len <= len) {
			fs.fdt_data = b + base + fs.fdt_ext_off;
			fs.fdt_len = fs.fdt_ext_len;
		}
	}
	if (cs.want || cs.forbid) {
		if (!fs.fdt_data || fdt_open(&inner, fs.fdt_data, fs.fdt_len) ||
		    fdt_walk(&inner, comp_cb, &cs) < 0) {
			msg("fit-check: no readable device tree (fdt-*) in the FIT");
			return EX_FAIL;
		}
		if (cs.want && !cs.root_has) {
			msg("fit-check: device tree root is not compatible with %s", cs.want);
			return EX_FAIL;
		}
		if (cs.forbid && cs.forbidden) {
			msg("fit-check: device tree has a \"%s\" compatible", cs.forbid);
			return EX_FAIL;
		}
	}
	printf("OK fit-check size %zu fit_totalsize %zu images", len, f.len);
	for (int j = 0; j < fs.nimages; j++)
		printf(" %s", fs.images[j]);
	printf("\n");
	free(b);
	return EX_OK;
}

/* layout: print the detected layout; exit 0 only when a gate passes */
static int cmd_layout(int argc, char **argv)
{
	int m;

	(void)argv;
	if (argc)
		return bad_usage();
	m = board_mode(1);
	printf("layout %s\n", mode_name(m));
	return m == MODE_NONE ? EX_FAIL : EX_OK;
}

static void usage(void)
{
	fprintf(stderr,
		"usage: %s <command> ...   (MTD: mtdN, /dev/mtdN or @partition-name)\n"
		"  layout\n"
		"  info <mtd>\n"
		"  read <mtd> <off> <len> --padbad|--skipbad [--sha256] [--allow-ecc]\n"
		"  write-seq <mtd> <off> <file>       (U-Boot 'nand read' order, max 16 MiB)\n"
		"  write-phys <mtd> <off> <file>      (PEB i -> PEB i, bad blocks must be 0xFF)\n"
		"  verify-phys <mtd> <off> <file>\n"
		"  env-write <mtd> <off> <file> --expect-cur <dump>\n"
		"  env-check <file> | <mtd> <off> [--names]\n"
		"  env-get <file> <key> | <mtd> <off> <key>\n"
		"  fit-check <file> [--max N] [--need NODE]... [--compat C] [--forbid C]\n"
		"exit: 0 ok, 1 fail/mismatch, 2 refused (flash untouched), 3 ECC error, 4 flash changed and failed\n",
		prog);
}

int main(int argc, char **argv)
{
	static const struct {
		const char *name;
		int (*fn)(int, char **);
	} cmds[] = {
		{ "layout", cmd_layout },
		{ "info", cmd_info },
		{ "read", cmd_read },
		{ "write-seq", cmd_write_seq },
		{ "write-phys", cmd_write_phys },
		{ "verify-phys", cmd_verify_phys },
		{ "env-write", cmd_env_write },
		{ "env-check", cmd_env_check },
		{ "env-get", cmd_env_get },
		{ "fit-check", cmd_fit_check },
	};

	if (argc < 2) {
		usage();
		return EX_REFUSED;
	}
	for (size_t i = 0; i < sizeof(cmds) / sizeof(cmds[0]); i++) {
		if (!strcmp(argv[1], cmds[i].name)) {
			int r = cmds[i].fn(argc - 2, argv + 2);

			if (fflush(stdout))
				return r ? r : EX_FAIL;
			return r;
		}
	}
	usage();
	return EX_REFUSED;
}
