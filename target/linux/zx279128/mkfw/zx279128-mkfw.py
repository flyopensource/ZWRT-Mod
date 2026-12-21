#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Build the ZXHN Z500 (ZX279128S) single-file sysupgrade image.

The output is a standard OpenWrt sysupgrade tar for board zte_zxhn-z500:

  sysupgrade-zte_zxhn-z500/CONTROL         BOARD=zte_zxhn-z500
  sysupgrade-zte_zxhn-z500/kernel          full mtd8 "kernel2" payload
  sysupgrade-zte_zxhn-z500/root            squashfs for mtd9 "openwrt"
  sysupgrade-zte_zxhn-z500/vendor_header   512-byte mtd13 "vendor_header"

The kernel2 payload starts with the 32-byte ZTE slot marker, followed by the
legacy uImage at +0x20, and is padded with 0xff to the whole 0x380000-byte
mtd8 partition.  U-Boot validates the uImage against the vendor header's
kernel CRC (header field +0x3c):

  crc32(kernel2[0x20 : 0x20 + 0x37fdcc])

The 512-byte vendor header is the stock header template with that CRC and
the two header CRCs (+0xa4 over the first 0xa4 bytes, +0x1fc over the first
0x1fc bytes) regenerated.  It is written last by platform_do_upgrade so a
power cut during the rootfs/kernel writes leaves the old header in place and
U-Boot falls back to the stock slot.
"""

import base64
import io
import os
import struct
import sys
import tarfile
import zlib

BOARD = "zte_zxhn-z500"
BOARD_DIR = "sysupgrade-" + BOARD

KERNEL_PART_SIZE = 0x380000
KERNEL_MARKER = bytes.fromhex("33333333cccccccc88888888dddddddd") + b"\xff" * 16
UIMAGE_OFFSET = 0x20
KERNEL_CRC_LEN = 0x37FDCC
ROOTFS_PART_SIZE = 0x800000

VHDR_SIZE = 0x200
VHDR_KERNEL_CRC_OFS = 0x3C
VHDR_HDR_CRC1_OFS = 0xA4
VHDR_HDR_CRC2_OFS = 0x1FC
VHDR_SLOT_MARKER_OFS = 0xF4

# Stock vhdr-s2 (mtd13 vendor_header) from the ZXHN Z500.  Fields:
#   +0x30 vendor_header offset relative to kernel2 (0x013e0000)
#   +0x34 kernel CRC length (0x0037fdcc)
#   +0x38 marker + reserved tail (0x234)
#   +0x3c crc32(kernel), +0xa4 crc32(header[0:0xa4]),
#   +0x1fc crc32(header[0:0x1fc])
VHDR_TEMPLATE_B64 = (
    "AAAAAAAAAAA4AgAAKgAAAFYxLjAuMC4yQjIuODAwMAAAAAAAAAAAAAAAAAABAAAAAAA+Acz9NwA0AgAAyg4qbAAABgEUAjgAEZm6"
    "4QAAcAAAAJABAAAAAAAAAAEAAAACAACQAQAAAAAAAAABWlhITiBaRTUwWCBWMS4wLjAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAQAAAAEAAABeZGadMjAyMzA1MzEyMTIyNDYAAAAAAAD//////////wAAAAgAAAEAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAADMzMzNmZmZmmZmZmczMzMwAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAABwAAAAAAIAAAACAACQAwAAAAIEAAAAAQAAANwi/lg="
)


def die(msg):
    print("zx279128s-mkfw: %s" % msg, file=sys.stderr)
    raise SystemExit(1)


def build_kernel2(uimage):
    if len(uimage) < 64 or uimage[:4] != b"\x27\x05\x19\x56":
        die("kernel input is not a legacy uImage")
    ih_size = struct.unpack_from(">I", uimage, 12)[0]
    if 64 + ih_size > len(uimage):
        die("truncated uImage (header says %d bytes, file is %d)" %
            (64 + ih_size, len(uimage)))
    if len(uimage) > KERNEL_CRC_LEN:
        die("uImage is %d bytes; mtd8 kernel2 CRC window is %d bytes" %
            (len(uimage), KERNEL_CRC_LEN))
    payload = KERNEL_MARKER + uimage
    if len(payload) > KERNEL_PART_SIZE:
        die("kernel2 payload exceeds mtd8 (%d > %d)" %
            (len(payload), KERNEL_PART_SIZE))
    return payload + b"\xff" * (KERNEL_PART_SIZE - len(payload))


def build_vendor_header(kernel2):
    vhdr = bytearray(base64.b64decode(VHDR_TEMPLATE_B64))
    if len(vhdr) != VHDR_SIZE:
        die("bad vendor header template size %d" % len(vhdr))
    if struct.unpack_from("<I", vhdr, 0x30)[0] != 0x013E0000:
        die("unexpected vendor header template layout (+0x30)")
    if struct.unpack_from("<I", vhdr, 0x34)[0] != KERNEL_CRC_LEN:
        die("unexpected vendor header template kernel CRC length (+0x34)")
    if vhdr[VHDR_SLOT_MARKER_OFS:VHDR_SLOT_MARKER_OFS + 16] != \
            bytes.fromhex("333333336666666699999999cccccccc"):
        die("unexpected vendor header template slot marker")

    kernel_crc = zlib.crc32(kernel2[UIMAGE_OFFSET:UIMAGE_OFFSET + KERNEL_CRC_LEN]) & 0xffffffff
    struct.pack_into("<I", vhdr, VHDR_KERNEL_CRC_OFS, kernel_crc)
    struct.pack_into("<I", vhdr, VHDR_HDR_CRC1_OFS,
                     zlib.crc32(vhdr[:VHDR_HDR_CRC1_OFS]) & 0xffffffff)
    struct.pack_into("<I", vhdr, VHDR_HDR_CRC2_OFS,
                     zlib.crc32(vhdr[:VHDR_HDR_CRC2_OFS]) & 0xffffffff)
    return bytes(vhdr)


def add_bytes(tar, name, data, mode=0o644):
    info = tarfile.TarInfo(name)
    info.size = len(data)
    info.mode = mode
    info.uid = info.gid = 0
    info.uname = info.gname = ""
    info.mtime = 0
    tar.addfile(info, io.BytesIO(data))


def add_dir(tar, name):
    info = tarfile.TarInfo(name)
    info.type = tarfile.DIRTYPE
    info.mode = 0o755
    info.uid = info.gid = 0
    info.uname = info.gname = ""
    info.mtime = 0
    tar.addfile(info)


def main(argv):
    if len(argv) != 4:
        die("usage: %s <uImage> <rootfs.squashfs> <out-sysupgrade.bin>" % argv[0])

    _, uimage_path, rootfs_path, out_path = argv
    try:
        with open(uimage_path, "rb") as f:
            uimage = f.read()
        with open(rootfs_path, "rb") as f:
            rootfs = f.read()
    except OSError as e:
        die(str(e))

    if rootfs[:4] != b"hsqs":
        die("rootfs input does not start with squashfs magic (hsqs)")
    if len(rootfs) > ROOTFS_PART_SIZE:
        die("rootfs is %d bytes; mtd9 openwrt is only %d bytes" %
            (len(rootfs), ROOTFS_PART_SIZE))

    kernel2 = build_kernel2(uimage)
    vhdr = build_vendor_header(kernel2)
    control = ("BOARD=%s\n" % BOARD).encode()

    out_tmp = out_path + ".tmp"
    try:
        with tarfile.open(out_tmp, "w", format=tarfile.USTAR_FORMAT) as tar:
            add_dir(tar, BOARD_DIR + "/")
            add_bytes(tar, BOARD_DIR + "/CONTROL", control)
            add_bytes(tar, BOARD_DIR + "/kernel", kernel2)
            add_bytes(tar, BOARD_DIR + "/root", rootfs)
            add_bytes(tar, BOARD_DIR + "/vendor_header", vhdr)
        os.replace(out_tmp, out_path)
    finally:
        if os.path.exists(out_tmp):
            os.unlink(out_tmp)

    print("zx279128s-mkfw: wrote %s (kernel2=%d, root=%d, vendor_header=%d)" %
          (out_path, len(kernel2), len(rootfs), len(vhdr)), file=sys.stderr)


if __name__ == "__main__":
    main(sys.argv)
