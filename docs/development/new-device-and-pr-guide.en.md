# ZWRT (`v4.0` / `ZFP V4.0` `next` Mainline) New Board Porting & Pull Request Standards

[简体中文](new-device-and-pr-guide.md) | **English** · [Back to Project Root](../../README.en.md) · [Documentation](../README.en.md)

This document defines the unified engineering standards and acceptance gates for submitting **new board ports, kernel driver fixes, userspace utilities, and LuCI app Pull Requests (PRs)** to the ZWRT `next` mainline (**ZWRT v4.0**: Linux `7.3.10` + four-zone `ZFP V4.0` three-layer hardware acceleration & dual-SoC microcode parity + decoupled 7-package userspace + `ZX279131` standalone target).

> [!IMPORTANT]
> **Read this guide in full before opening a PR.** Submissions that violate factory partition protection, board-file isolation, `100% 0-offset` owner-patch folding, or the **`ZFP` microcode `Register → Arm → Scrub` lifecycle** cannot be merged directly.

---

## 1. PR Review Lanes & Target Branch

1. **Target Branch**: Submit all ZWRT v4.0 board ports, fixes, and enhancements against the **`next`** mainline branch.
2. **Three-Tier Review Lanes (`Green` / `Yellow` / `Red`)**:

| Lane | Touched Paths | Core Admission Criteria |
| :--- | :--- | :--- |
| **Green Lane**<br>*(Community board drop-in, fast-track review)* | Standalone board `.dts` + `image/boards/community/<vendor>_<model>.mk` (or `target/linux/zx279131/image/boards/*.mk`; optional `docs/flashing/ttl-flash-<model>.md`, `README.md`, `README.en.md`) | Wildcard-loaded with zero edits to shared `Config.in` or `pon-onus.mk`. If a new peripheral (new BOSA calibration, PHY/SerDes table, or generic helper) is required, extend shared modules via **generic DT properties** in a separate commit — **never hardcode `board_name` checks**. Attach OEM hardware evidence. |
| **Yellow Lane**<br>*(Userspace packages & LuCI)* | `package/zte/*`, `package/fxfall/*`, `package/zx279131/*`, `feeds/luci/*` | Respect the **7-package × 9 standalone native ELF** boundaries (never copy `.c` files across packages, never re-bundle business logic into `zte-core`, zero `libm` in hot-path commands/daemons); C11 builds must pass `-Wall -Wextra -ffunction-sections -fdata-sections -Wl,--gc-sections` with zero warnings. |
| **Red Lane**<br>*(Kernel patches, shared `.dtsi`, `ZFP` microcode, `base-files`)* | `target/linux/zte/patches-7.3/*`, `*.dtsi`, `config-7.3`, `target/linux/zte/base-files/*`, `include/*` | Open an Issue explaining root cause first when non-trivial. All patches must apply with **`100% 0-offset / 0-fuzz`** (`patch -p1 -F0`), fixes to existing ZTE drivers must be **folded back into their owning patch** (no stacked `7xx-fix-*` fragments), and any PPU microcode touch must pass the full **`ZFP` `Register → Arm → Scrub` lifecycle** and `zwrt-ppu-selftest --all` (`FAIL=0`). |

---

## 2. Ten Mandatory OEM Hardware Facts Before Porting

**Never copy `mtdparts`, GPIO pins, or BOSA settings blindly from another board.** Different carrier batches of identical-looking enclosures frequently differ in `parameter tags` size (`2 MiB` vs. `4 MiB`), optical I2C buses, or 2.5G PHY addresses. Capture these 10 facts from stock UART/shell first:

1. **SoC Generation & `product_vid`**:
   - Distinguish `ZX279133` (dual-core A53), `ZX279132` (quad-core A53, requiring `fit-64bit` + Zone E1 SPR prologue), and `ZX279131` (standalone PP/SW without NPU, under `target/linux/zx279131`);
   - Record `board_info_id` (`vid`) and `board_info_name` from `/proc/cmdline`, `dmesg`, or `/proc/device-tree/soc/bdinfo@0`.
2. **RAM Size & EL3 `secmon` Carveout**:
   - Inspect `/proc/cmdline` (e.g., `mem=512M`, `patch=9ff70000`) and `/proc/iomem`; preserve `secmon_reserved` (`no-map`) when present. Note that `16 MiB se-hash` (`@ 0x90000000`) is already reserved in shared `.dtsi` (**do NOT add the decommissioned `32 MiB se-ddr` node**).
3. **Flash Controller & Exact Partition Table (Highest Redline)**:
   - Record exact `cat /proc/mtd` offsets/sizes, SPI-NAND (`&spifc`) vs. parallel Denali NAND (`&nand`), and eraseblock size;
   - Verify whether `parameter tags` is `2 MiB` or `4 MiB` and whether a trailing `1 MiB` `bbt_reserved` exists. Mark **every** factory bootloader, optical/Wi-Fi calibration, and metadata partition (`u-boot`/`boot`, `others`, `parameter tags`, `GN25L95_datas`, `wlan`/`wlan_ext`, `usercfg`, `middle`/`middleware`, `dbus`, `bbt_reserved`) as `read-only;`.
4. **U-Boot Boot Mechanism & FIT Configuration Name**:
   - Check `printenv` / `iminfo` for stock `zxboot` (`0x99999999`-wrapped `kernel1` pure-FIT slot with `#conf@<ZXICVID>` or `#conf@133`), raw FIT `kernel` (`#config-1` / `#conf@132SG`), or Syzygy `prod-single-104` dual-UBI.
5. **2.5G Ethernet Topology**:
   - **Topology A (Direct SoC `XMAC1` / `UNI SerDes`)**: e.g., `SG350H`, `F7005MV3/TV3`, `SK-D840N`, `G7615` — bind `&nppt { label = "lan1"; phy-handle = <&phy2g5>; };`;
   - **Topology B (`ZX279201` Companion Switch over `SSP0` + `10GBASE-R` `UNI57`)**: e.g., `G7615AV5`, `G7615V2`, `G7715V5`, `DCMG150`, `FXM6000` — declare `&ssp0 { zx279201 ... }` and `zte,companion-port` (automatically arms `zfp-x2g5` offload);
   - Verify exact Clause-45 PHY ID (`RTL8221B`, `RTL8226B`, `YT8821`, `GPY211C`, `ZX279051`), MDIO bus, address, and reset GPIO.
6. **1G Internal GE Port Mapping**:
   - Map internal `ZX279051` GE PHYs (`port@0..3`) to physical silk-screen labels (`lan2..lan5`) under `&direct_ge_ports`.
7. **PON Optical Bus, Pad Drive & BOSA Calibration Source**:
   - Verify optical I2C pins (`&pon_i2c` or hardware `&i2c0`), `&pinctrl { zte,pad-cfg = <...>; }`, `txp-gpios` / `opsd-gpios` polarities, and single/dual-BoB BOSA models (`GN28L95/96/97`, `GN25L95`, `UX3360/61`, `ZX279511`).
8. **Wi-Fi Silicon & Calibration Partition**:
   - **Non-Wi-Fi (`0-WOE`)**: Leave `&pcie0/1` and `&woe` disabled (`ZFP V4.0` scrubs all WOE slots to `100% IDLE`);
   - **MT7916 Wi-Fi 6**: Reserve `32 MiB woe_ddr_reserved @ 0x93000000`, enable `&pcie0/1`, `&msi0/1`, `&woe` (16B descriptors), and bundle `kmod-mt7915e kmod-mt7916-firmware wpad-openssl zte-wlan-caldata`;
   - **QCN9224 / QCN6224 / MT7993 Wi-Fi 7**: Declare `zte,woe-ext-desc-32b` + `kmod-ath12k` (Qualcomm) or `kmod-mt7996e` + `zte-wlan-caldata` (MediaTek).
9. **USB Controller Gating (Tied to `zfp-usb` Slot Scrubbing)**:
   - Boards without physical USB ports **must explicitly set `&usb2` and `&usb3` to `status = "disabled"`** so `ZFP V4.0` scrubs `zfp-usb` back to `IDLE`.
10. **Front-Panel LEDs & Buttons**:
    - Distinguish direct `gpio-leds` vs. `zte,zx279133-led-sr` shift registers; mark unverified pins as `Candidate` rather than fabricating hardware verification claims.

---

## 3. Two-File Drop-In Templates & De-Branded Node Names

### 3.1 Mandatory De-Branded Naming (`v4.0`)

| Retired Legacy Pattern (Forbidden) | `v4.0` Canonical Pattern | Reason |
| :--- | :--- | :--- |
| `&sg351_ge` / `"zte,zx279133-sg351-ge-ports"` | **`&direct_ge_ports`** | Unified driver `zx279133-ge.ko` |
| `"zte,zx279133-sg351-pon"` | **`&pon_port`** (`"zte,zx279133-pon"` / `"zte,zx279132-pon"`) | Shared in `zx27913{3,2}-xgpon-onu.dtsi` |
| `case "$board"` inside `02_network` / `01_leds` | **`label = "lanX"`** in DTS ports & `led-*` in `aliases` | Auto-discovered by `02_network` & `zte-wan-ports` |
| Embedding `.dts` inside `patches-7.3/*.patch` | **`target/linux/zte/files/arch/arm64/boot/dts/zte/<soc>-<vendor>-<model>.dts`** | Auto-compiled by wildcard Makefile |
| Editing `image/Config.in` or crowding `pon-onus.mk` | **`target/linux/zte/image/boards/community/<vendor>_<model>.mk`** | Auto-included by `image/Makefile` |

### 3.2 Board Image Profile Template (`image/boards/community/<vendor>_<model>.mk`)

```makefile
# SPDX-License-Identifier: GPL-2.0-only

define Device/vendor_modelname
  $(Device/zte-xgpon-onu-nand-ubi)
  DEVICE_VENDOR := Vendor
  DEVICE_MODEL := ModelName
  DEVICE_DTS := zx279133-vendor-modelname
  KERNEL_SIZE := 16384k
  SUPPORTED_DEVICES := vendor,modelname
  # For MT7916 Wi-Fi 6 boards, add:
  # DEVICE_PACKAGES += kmod-mt7915e kmod-mt7916-firmware wpad-openssl zte-wlan-caldata $(ZTE_WIFI_MESH_PACKAGES)
  # MANDATORY until persistent flash + rollback are verified on real hardware:
  IMAGES :=
endef
TARGET_DEVICES += vendor_modelname
```

> **Note**: Never place SoC-wide compatibles (`zte,zx279133`, `zte,zx279132`, `zte,133`, `zte,132`) in `SUPPORTED_DEVICES` (enforced by CI to prevent accidental cross-board flashing).

---

## 4. Kernel Patch Hygiene, 7-Package Boundaries & `ZFP V4.0` Slot Lifecycle

1. **7-Package Decoupled Userspace**: Keep changes scoped to their owning package (`zte-core`, `zte-client-limits`, `zte-wan-ports`, `npu-qos`, `sqm-npu-policy`, `zte-pon-tools`, `zte-fwslot`); never set `DEFAULT:=y` on hardware-specific packages.
2. **`100% 0-offset / 0-fuzz` & Owner-Patch Folding**: All patches in `target/linux/zte/patches-7.3/` must apply cleanly with `patch -p1 -F0`. Fold bug fixes directly into their owning driver patch rather than stacking `7xx-fix-*` patches.
3. **`ZFP V4.0` `Register → Arm → Scrub` Microcode Lifecycle**:
   - **Register**: Claim slots strictly from open pools (`Zone E1 9324..10799` [1,476 slots, clear of `ZX279132` `8956..9323` trampolines/prologue], `Zone E2A 11328..11799` [472 slots, after `zfp-fttr` `11316..11327`], or `Zone E2B 11880..12207` [328 slots]) and update [`../architecture/zfp-v4-acceleration.md`](../architecture/zfp-v4-acceleration.md). **`Zone G 5748..8191` (2,444 slots) is strictly frozen** for `<= 16`-slot direct `13-bit CBR/BREG` stubs only.
   - **Arm**: Use 4-word-aligned `ZFP_<MOD>_PC` / `ZFP_<MOD>_WORDS` macros + `static_assert`s, keep `>= 1` cycle guard between `SPR` writes and reads, avoid nested `CALL`s or `0x533`/`bank2` leaks, and write/verify the high-address body before `-ESTALE`-checked hook patching.
   - **Scrub**: When hardware is absent or a feature is disabled, restore the stock hook first → `usleep_range(10, 20)` drain → scrub 100% of owned slots to `IDLE` (`0x0018000000000040ULL`).

---

## 5. Ten Hard PR Rejection Redlines

1. Altering or removing `read-only;` from factory bootloader/calibration partitions, or copying `parameter tags` offsets without live `/proc/mtd` proof.
2. Emitting `squashfs-sysupgrade.bin` on an initial port before persistent flash and recovery are verified on hardware (must set `IMAGES :=`).
3. Embedding `.dts`/`.dtsi` inside `patches-7.3/*.patch` or hardcoding single-board `case` branches in `02_network`, `01_leds`, or `image/Config.in`.
4. Re-introducing retired `sg351-ge` names, retired `se-ddr` nodes, or `of_machine_is_compatible("vendor,specific-board")` C checks.
5. Adding `ubifs` to `target/linux/zte/Makefile` `FEATURES` or setting `DEFAULT:=y` on board-specific packages.
6. Any patch line offset/fuzz (`patch -p1 -F0` failure), un-folded `7xx-fix-*` patch stacking, or new compiler warnings.
7. Violating the 7-package userspace boundaries or linking `libm` into hot-path daemons.
8. Unregistered `PC` addresses, non-`CBR` blocks inside `Zone G < 8192`, missing `static_assert`s, or incomplete `IDLE` scrubbing (including leaving `&usb2/&usb3` enabled on USB-less boards).
9. Committing `.config`, `*.defconfig`, build artifacts, keys, or unredacted SN / LOID / MAC / PPPoE credentials / stock firmware dumps.
10. Introducing closed-source `.ko` blobs (such as legacy `mt_wifi`), code obfuscation, or encrypted diagnostic archives.

---

## 6. Pre-PR Verification Commands & PR Checklist

```bash
# 1. Generate minimal 3-line .config
printf 'CONFIG_TARGET_zte=y\nCONFIG_TARGET_zte_zx279133=y\nCONFIG_TARGET_zte_zx279133_DEVICE_<vendor>_<model>=y\n' > .config
make defconfig

# 2. Verify 100% 0-offset / 0-fuzz across all kernel patches
make target/linux/clean
make target/linux/prepare QUILT= V=s 2>&1 | tee /tmp/prepare.log
grep -E "offset|fuzz|FAILED" /tmp/prepare.log && echo "FAIL" || echo "PASS: 100% 0-offset"

# 3. Compile kernel, DTB, and touched packages cleanly
make target/linux/compile -j$(nproc) V=s
```

On real hardware, attach the output of:

```bash
zwrt-ppu-selftest --all
zwrt-ppu-selftest --all --json
```
