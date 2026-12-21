// SPDX-License-Identifier: GPL-2.0-only
/*
 * Minimal boot-shim /init embedded into ZX279128 persistent kernels.
 *
 * Stock U-Boot passes root=/dev/mtdblock8 rootfstype=jffs2 for kernel2,
 * which mismatches our SquashFS rootfs in the "openwrt" MTD partition (mtd9)
 * and UBIFS overlay in "rootfs_data" (mtd10).  This shim locates both
 * partitions by /proc/mtd label, mounts SquashFS read-only on /rom, attaches
 * UBI on rootfs_data (creating volume 0 if empty), mounts OverlayFS on
 * /newroot (falling back to tmpfs overlay if UBIFS fails), and switches root
 * to /sbin/init.
 */

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <mtd/ubi-user.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>

static void log_msg(const char *msg)
{
	fprintf(stderr, "zx279128-init: %s\n", msg);
}

static int find_mtd_by_name(const char *target)
{
	FILE *fp;
	char line[256];
	int idx = -1;

	fp = fopen("/proc/mtd", "r");
	if (!fp)
		return -1;

	while (fgets(line, sizeof(line), fp)) {
		unsigned int num;
		char *q1, *q2;

		if (sscanf(line, "mtd%u:", &num) != 1)
			continue;
		q1 = strchr(line, '"');
		if (!q1)
			continue;
		q2 = strchr(q1 + 1, '"');
		if (!q2)
			continue;
		*q2 = '\0';
		if (strcmp(q1 + 1, target) == 0) {
			idx = (int)num;
			break;
		}
	}

	fclose(fp);
	return idx;
}

static int wait_for_path(const char *path, int max_ms)
{
	struct stat st;
	int elapsed = 0;

	while (elapsed < max_ms) {
		if (stat(path, &st) == 0)
			return 0;
		usleep(50 * 1000);
		elapsed += 50;
	}
	return -1;
}

static int read_sysfs_i64(const char *path, int64_t *out)
{
	FILE *fp;
	long long val;

	fp = fopen(path, "r");
	if (!fp)
		return -1;
	if (fscanf(fp, "%lld", &val) != 1) {
		fclose(fp);
		return -1;
	}
	fclose(fp);
	*out = (int64_t)val;
	return 0;
}

static int ensure_ubi_rootfs_data(int mtd_idx)
{
	struct ubi_attach_req att;
	int fd;

	if (wait_for_path("/dev/ubi_ctrl", 3000) != 0)
		return -1;

	fd = open("/dev/ubi_ctrl", O_RDWR);
	if (fd < 0)
		return -1;

	memset(&att, 0, sizeof(att));
	att.ubi_num = 0;
	att.mtd_num = mtd_idx;
	att.vid_hdr_offset = 0;
	att.max_beb_per1024 = 0;

	if (ioctl(fd, UBI_IOCATT, &att) < 0 && errno != EEXIST && errno != EBUSY) {
		fprintf(stderr, "zx279128-init: UBI_IOCATT mtd%d failed: %s\n",
			mtd_idx, strerror(errno));
		close(fd);
		return -1;
	}
	close(fd);

	if (wait_for_path("/dev/ubi0_0", 1500) == 0)
		return 0;

	/* Fresh/wiped UBI device: create dynamic rootfs_data volume 0. */
	if (wait_for_path("/dev/ubi0", 1500) != 0)
		return -1;

	int64_t avail_eb = 0, eb_size = 0;
	if (read_sysfs_i64("/sys/class/ubi/ubi0/avail_eraseblocks", &avail_eb) != 0 ||
	    read_sysfs_i64("/sys/class/ubi/ubi0/eraseblock_size", &eb_size) != 0 ||
	    avail_eb <= 0 || eb_size <= 0)
		return -1;

	fd = open("/dev/ubi0", O_RDWR);
	if (fd < 0)
		return -1;

	struct ubi_mkvol_req mkvol;
	memset(&mkvol, 0, sizeof(mkvol));
	mkvol.vol_id = 0;
	mkvol.alignment = 1;
	mkvol.bytes = avail_eb * eb_size;
	mkvol.vol_type = UBI_DYNAMIC_VOLUME;
	mkvol.name_len = (int16_t)strlen("rootfs_data");
	memcpy(mkvol.name, "rootfs_data", mkvol.name_len);

	if (ioctl(fd, UBI_IOCMKVOL, &mkvol) < 0 && errno != EEXIST) {
		fprintf(stderr, "zx279128-init: UBI_IOCMKVOL failed: %s\n",
			strerror(errno));
		close(fd);
		return -1;
	}
	close(fd);

	return wait_for_path("/dev/ubi0_0", 2000);
}

static int mount_overlay_storage(void)
{
	int data_mtd = find_mtd_by_name("rootfs_data");

	if (data_mtd >= 0 && ensure_ubi_rootfs_data(data_mtd) == 0) {
		if (mount("/dev/ubi0_0", "/ovl", "ubifs", MS_NOATIME, NULL) == 0)
			return 0;
		fprintf(stderr, "zx279128-init: mount ubifs /dev/ubi0_0 failed: %s\n",
			strerror(errno));
	}

	log_msg("falling back to tmpfs overlay");
	return mount("tmpfs", "/ovl", "tmpfs", 0, "mode=0755");
}

int main(int argc, char **argv)
{
	char root_dev[64];
	int root_mtd;
	char *init_argv[] = { "/sbin/init", NULL };
	(void)argc;
	(void)argv;

	mkdir("/dev", 0755);
	mkdir("/proc", 0755);
	mkdir("/sys", 0755);
	mkdir("/rom", 0755);
	mkdir("/ovl", 0755);
	mkdir("/newroot", 0755);

	(void)mount("devtmpfs", "/dev", "devtmpfs", 0, NULL);
	(void)mount("proc", "/proc", "proc", 0, NULL);
	(void)mount("sysfs", "/sys", "sysfs", 0, NULL);

	root_mtd = find_mtd_by_name("openwrt");
	if (root_mtd < 0)
		root_mtd = 9;

	snprintf(root_dev, sizeof(root_dev), "/dev/mtdblock%d", root_mtd);
	if (wait_for_path(root_dev, 5000) != 0) {
		fprintf(stderr, "zx279128-init: %s did not appear\n", root_dev);
		return 1;
	}

	if (mount(root_dev, "/rom", "squashfs", MS_RDONLY, NULL) != 0) {
		fprintf(stderr, "zx279128-init: mount squashfs %s failed: %s\n",
			root_dev, strerror(errno));
		return 1;
	}

	if (mount_overlay_storage() != 0) {
		log_msg("failed to mount any overlay storage");
		return 1;
	}

	(void)mkdir("/ovl/upper", 0755);
	(void)mkdir("/ovl/work", 0755);

	if (mount("overlayfs:/overlay", "/newroot", "overlay", MS_NOATIME,
		  "lowerdir=/rom,upperdir=/ovl/upper,workdir=/ovl/work") != 0) {
		fprintf(stderr, "zx279128-init: mount overlay failed: %s\n",
			strerror(errno));
		return 1;
	}

	(void)mount("/rom", "/newroot/rom", NULL, MS_MOVE, NULL);
	(void)mount("/ovl", "/newroot/overlay", NULL, MS_MOVE, NULL);
	(void)mount("/dev", "/newroot/dev", NULL, MS_MOVE, NULL);
	(void)umount2("/proc", MNT_DETACH);
	(void)umount2("/sys", MNT_DETACH);

	if (chdir("/newroot") != 0 ||
	    mount(".", "/", NULL, MS_MOVE, NULL) != 0 ||
	    chroot(".") != 0 ||
	    chdir("/") != 0) {
		fprintf(stderr, "zx279128-init: switch_root failed: %s\n",
			strerror(errno));
		return 1;
	}

	execv("/sbin/init", init_argv);
	fprintf(stderr, "zx279128-init: exec /sbin/init failed: %s\n",
		strerror(errno));
	return 1;
}
