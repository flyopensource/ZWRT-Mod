// SPDX-License-Identifier: GPL-2.0-only
/*
 * Test shim for zwrt-nandblk: LD_PRELOAD this into a dynamically linked host
 * build of the helper (LD_PRELOAD does not work on the static target binary)
 * to run it against plain files standing in for the G100 MTD partitions.
 * Modelled on package/zte/zte-fwslot/test/fakemtd.c.
 *
 *   FAKE_ROOT        holds dev/mtdN, sys/class/mtd/mtdN/{name,offset,size,
 *                    erasesize,writesize}, sys/class/ubi/ubiN/mtd_num,
 *                    proc/mtd, proc/mounts, proc/cmdline,
 *                    proc/device-tree/compatible
 *   FAKE_BAD         "N:0xofs,..." bad blocks (offsets relative to mtdN)
 *   FAKE_WRITE_FAIL  "N:0xofs,..." blocks whose page writes fail
 *   FAKE_ERASE_FAIL  "N:0xofs,..." blocks that refuse to be erased
 *   FAKE_ECC_FAIL    "N:0xofs,..." blocks whose reads count as uncorrectable
 *   FAKE_WLOG        file that gets one "N 0xofs" line per page write
 *
 * Geometry: 0x40000 erase blocks, 0x1000 pages, like the G100 SPI-NAND.
 * Bad blocks are never marked by the helper, so MEMSETBADBLOCK is refused.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <mtd/mtd-user.h>

#define ERASESIZE 0x40000
#define WRITESIZE 0x1000
#define MAXFD 1024

static int fd_dev[MAXFD];	/* mtd index + 1 of a tracked fd, else 0 */
static unsigned int ecc_failed[256];

static const char *root(void)
{
	const char *r = getenv("FAKE_ROOT");

	if (!r) {
		fprintf(stderr, "fakemtd: FAKE_ROOT is not set\n");
		exit(99);
	}
	return r;
}

static const char *map(const char *path, char *buf, size_t n)
{
	static const char *const prefix[] = {
		"/dev/mtd", "/sys/class/mtd", "/sys/class/ubi", "/proc/mtd",
		"/proc/mounts", "/proc/cmdline", "/proc/device-tree",
	};

	for (unsigned i = 0; i < sizeof(prefix) / sizeof(prefix[0]); i++) {
		if (!strncmp(path, prefix[i], strlen(prefix[i]))) {
			snprintf(buf, n, "%s%s", root(), path);
			return buf;
		}
	}
	return path;
}

static int in_list(const char *env, int dev, unsigned long long ofs)
{
	const char *p = getenv(env);

	while (p && *p) {
		int d;
		unsigned long long o;

		if (sscanf(p, "%d:%llx", &d, &o) == 2 && d == dev &&
		    ofs / ERASESIZE == o / ERASESIZE)
			return 1;
		p = strchr(p, ',');
		if (p)
			p++;
	}
	return 0;
}

static int dev_of(int fd)
{
	return (fd >= 0 && fd < MAXFD) ? fd_dev[fd] - 1 : -1;
}

static int track(int fd, const char *orig)
{
	int idx;

	if (fd >= 0 && fd < MAXFD) {
		fd_dev[fd] = 0;
		if (sscanf(orig, "/dev/mtd%d", &idx) == 1 && idx >= 0 && idx < 256)
			fd_dev[fd] = idx + 1;
	}
	return fd;
}

int open(const char *path, int flags, ...)
{
	static int (*real)(const char *, int, ...);
	char buf[512];
	mode_t mode = 0;

	if (!real)
		real = dlsym(RTLD_NEXT, "open");
	if (flags & O_CREAT) {
		va_list ap;

		va_start(ap, flags);
		mode = va_arg(ap, int);
		va_end(ap);
	}
	return track(real(map(path, buf, sizeof(buf)), flags, mode), path);
}
int open64(const char *path, int flags, ...) __attribute__((alias("open")));

FILE *fopen(const char *path, const char *mode)
{
	static FILE *(*real)(const char *, const char *);
	char buf[512];

	if (!real)
		real = dlsym(RTLD_NEXT, "fopen");
	return real(map(path, buf, sizeof(buf)), mode);
}
FILE *fopen64(const char *path, const char *mode) __attribute__((alias("fopen")));

DIR *opendir(const char *path)
{
	static DIR *(*real)(const char *);
	char buf[512];

	if (!real)
		real = dlsym(RTLD_NEXT, "opendir");
	return real(map(path, buf, sizeof(buf)));
}

int close(int fd)
{
	static int (*real)(int);

	if (!real)
		real = dlsym(RTLD_NEXT, "close");
	if (fd >= 0 && fd < MAXFD)
		fd_dev[fd] = 0;
	return real(fd);
}

ssize_t pread(int fd, void *buf, size_t n, off_t off)
{
	static ssize_t (*real)(int, void *, size_t, off_t);
	int dev = dev_of(fd);

	if (!real)
		real = dlsym(RTLD_NEXT, "pread");
	if (dev >= 0) {
		for (unsigned long long o = (unsigned long long)off; o < (unsigned long long)off + n;
		     o = (o / ERASESIZE + 1) * ERASESIZE)
			if (in_list("FAKE_ECC_FAIL", dev, o))
				ecc_failed[dev]++;
	}
	return real(fd, buf, n, off);
}
ssize_t pread64(int fd, void *buf, size_t n, off_t off) __attribute__((alias("pread")));

ssize_t pwrite(int fd, const void *buf, size_t n, off_t off)
{
	static ssize_t (*real)(int, const void *, size_t, off_t);
	int dev = dev_of(fd);

	if (!real)
		real = dlsym(RTLD_NEXT, "pwrite");
	if (dev >= 0) {
		const char *log = getenv("FAKE_WLOG");

		if (off % WRITESIZE || n != WRITESIZE) {
			errno = EINVAL;
			return -1;
		}
		if (in_list("FAKE_WRITE_FAIL", dev, (unsigned long long)off)) {
			errno = EIO;
			return -1;
		}
		if (log) {
			FILE *f = fopen(log, "a");

			if (f) {
				fprintf(f, "%d 0x%llx\n", dev, (unsigned long long)off);
				fclose(f);
			}
		}
	}
	return real(fd, buf, n, off);
}
ssize_t pwrite64(int fd, const void *buf, size_t n, off_t off) __attribute__((alias("pwrite")));

#ifdef __GLIBC__
typedef unsigned long fakemtd_ioctl_req_t;
#else
typedef int fakemtd_ioctl_req_t;
#endif

int ioctl(int fd, fakemtd_ioctl_req_t req, ...)
{
	static int (*real)(int, fakemtd_ioctl_req_t, ...);
	static ssize_t (*rpwrite)(int, const void *, size_t, off_t);
	va_list ap;
	void *arg;
	int dev = dev_of(fd);

	va_start(ap, req);
	arg = va_arg(ap, void *);
	va_end(ap);
	if (dev < 0) {
		if (!real)
			real = dlsym(RTLD_NEXT, "ioctl");
		return real(fd, req, arg);
	}

	switch ((unsigned)req) {
	case (unsigned)MEMGETINFO: {
		struct mtd_info_user *i = arg;
		struct stat st;

		fstat(fd, &st);
		memset(i, 0, sizeof(*i));
		i->type = MTD_NANDFLASH;
		i->flags = MTD_WRITEABLE;
		i->size = st.st_size;
		i->erasesize = ERASESIZE;
		i->writesize = WRITESIZE;
		i->oobsize = 256;
		return 0;
	}
	case (unsigned)MEMGETBADBLOCK: {
		unsigned long long ofs = *(long long *)arg;

		return in_list("FAKE_BAD", dev, ofs);
	}
	case (unsigned)MEMSETBADBLOCK:
		errno = EPERM;
		return -1;
	case (unsigned)ECCGETSTATS: {
		struct mtd_ecc_stats *s = arg;

		memset(s, 0, sizeof(*s));
		s->failed = ecc_failed[dev];
		return 0;
	}
	case (unsigned)MEMERASE: {
		struct erase_info_user *e = arg;
		static unsigned char ff[ERASESIZE];

		if (!rpwrite)
			rpwrite = dlsym(RTLD_NEXT, "pwrite");
		memset(ff, 0xff, sizeof(ff));
		if (e->start % ERASESIZE || e->length % ERASESIZE) {
			errno = EINVAL;
			return -1;
		}
		for (unsigned long long o = e->start; o < (unsigned long long)e->start + e->length;
		     o += ERASESIZE) {
			if (in_list("FAKE_ERASE_FAIL", dev, o) || in_list("FAKE_BAD", dev, o)) {
				errno = EIO;
				return -1;
			}
			if (rpwrite(fd, ff, ERASESIZE, (off_t)o) != ERASESIZE)
				return -1;
		}
		return 0;
	}
	}
	errno = ENOTTY;
	return -1;
}
