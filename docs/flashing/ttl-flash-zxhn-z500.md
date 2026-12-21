# ZTE ZXHN Z500（ZX279128S）TTL / TFTP 刷机教程

本教程适用于 **中国电信 ZXHN Z500（硬件版本 V11）**，SoC 为 **ZX279128S（双核 ARMv7 Cortex-A9，1000 MHz）**，128 MiB RAM，128 MiB Winbond `W25N01GV` SPI-NAND。

> [!WARNING]
> **保护红线：`mtd1 Bootloader`、`mtd6 kernel1`、`mtd11 slot_c`、`mtd12 slot_b` 一律只读保留，绝不擦写。**
> - 当前不改动原厂 SPL / U-Boot，也不写 `saveenv`。
> - 持久化系统只使用 `mtd8 kernel2`、`mtd9 openwrt` 和 `mtd13 vendor_header`。
> - `mtd7 rootfs` 是原厂根文件系统，不需要写入；`mtd10 rootfs_data` 是 ZWRT 的 UBI overlay。
> - 每次写入前先备份 `mtd8`、`mtd9`、`mtd13`，并确认分区名和偏移。
> - 3.3V USB-TTL **只接 TX / RX / GND，不要接 VCC**。

## 一、当前支持状态

| 项目 | 状态 |
| :--- | :--- |
| RAM initramfs（U-Boot TFTP 引导） | 已实测；可从仓库 独立 `zx279128` 目标（`target/linux/zx279128`）编译出 `*-initramfs.uImage` |
| 以太网 / 基础路由 / NAT / 硬件流卸载 | 已实测；1× WAN + 2× LAN 均为 SoC 集成 GE PHY |
| NAND 持久化（`kernel2 + openwrt + vendor_header`） | 已真机验证：`kernel2` 内嵌启动 initramfs，挂载 `mtd9 openwrt` squashfs 与 `mtd10 rootfs_data` UBI overlay 后 `switch_root`，可冷启动进入持久化 ZWRT |
| SSH / LuCI 基础管理 | 已实测（需使用包含 LuCI 或 overlay payload 的 rootfs） |
| MT7613BE 5 GHz / MT7603E 2.4 GHz Wi-Fi | 驱动已编入，**尚未验证** |
| 单文件 `squashfs-sysupgrade.bin` | **已真机实测**：自动打包 `kernel2` + squashfs + `vendor_header`，`platform.sh` 拆分写入 `mtd9/mtd8/mtd13`；已走通“RAM initramfs 首次 sysupgrade → 重启进入持久化 ZWRT → 持久化系统内再次 sysupgrade”，overlay 配置保留 |

## 二、硬件与分区

### 2.1 硬件连接

- 串口：`115200 8N1`，无流控，Linux 控制台设备 `ttyAMA0`。
- 网口：`wan`（外网/上游）、`lan1`、`lan2`（交换口，默认同属 `br-lan`）。
- U-Boot 阶段 PC 接 Z500 的 **LAN1**；PC 静态 IP 与 U-Boot 的 `ipaddr` / `serverip` 设为同一网段即可。
- TFTP 防火墙放行 **UDP 69**。

### 2.2 SPI-NAND 分区表

| MTD | 名称 | 偏移 | 大小 | 用途 / 权限 |
| :--- | :--- | :--- | :--- | :--- |
| mtd0 | `Whole flash` | `0x0000000` | 128 MiB | 整片 |
| mtd1 | `Bootloader` | `0x0000000` | `0x100000` | 原厂 SPL / U-Boot，**只读保留** |
| mtd2 | `tag` | `0x0100000` | `0x100000` | 原厂参数，保留 |
| mtd3 | `wifi` | `0x0200000` | `0x100000` | 无线校准，保留 |
| mtd4 | `usercfg` | `0x0300000` | `0x200000` | 原厂配置，保留 |
| mtd5 | `defcfg` | `0x0500000` | `0x200000` | 原厂默认配置，保留 |
| mtd6 | `kernel1` | `0x0700000` | `0x380000` | 原厂内核 / 恢复锚点，**只读保留** |
| mtd7 | `rootfs` | `0x0a80000` | `0x1060000` | 原厂 rootfs，保留 |
| mtd8 | `kernel2` | `0x2000000` | `0x380000` | ZWRT 内核槽 |
| mtd9 | `openwrt` | `0x3400000` | `0x800000` | ZWRT squashfs rootfs |
| mtd10 | `rootfs_data` | `0x3c00000` | `0x4200000` | ZWRT overlay（UBI） |
| mtd11 | `slot_c` | `0x7e00000` | `0x100000` | 尾部槽，保留 |
| mtd12 | `slot_b` | `0x7f00000` | `0x100000` | 尾部槽，保留 |
| mtd13 | `vendor_header` | `0x33e0000` | `0x20000` | 仅前 `0x200` 字节有效；kernel CRC / 版本头 |

## 三、编译 RAM 引导镜像

```bash
./scripts/feeds update -a
./scripts/feeds install -a

# 可选但推荐：应用 ZX279128S 的 LuCI 适配补丁
# （Cortex-A9 / 频率显示、概览 PPE 计数、防火墙卸载选项、状态页 ACL）
git -C feeds/luci apply "$(pwd)/docs/patches/luci-zx279128s.patch"

cat > .config <<'EOF'
CONFIG_TARGET_zx279128=y
CONFIG_TARGET_zx279128_generic=y
CONFIG_TARGET_zx279128_generic_DEVICE_zte_zxhn-z500=y
EOF

make defconfig
# 如需 Web 管理页，在 menuconfig 中勾选 luci / luci-theme-design 等
# （以及 zte-iptv 等 overlay 插件，见下文空间说明）
make -j$(nproc)
```

> 仓库当前默认的 ZXHN Z500 profile 只编入基础路由和 Wi-Fi 驱动，不默认勾选 LuCI；请按需在 `.config` 或 `menuconfig` 中启用 LuCI 与插件。LuCI 补丁按 `feeds.conf.default` 当前固定的 `fxfall/luci` 提交生成，若之后 feed 更新导致补丁上下文变化，请手工合入相同修改。

产物位于 `bin/targets/zx279128/generic/`，包含：

- `zwrt-zte-zx279128s-zte_zxhn-z500-squashfs-sysupgrade.bin`：单文件升级镜像（标准 OpenWrt sysupgrade tar + 追加的 fwtool metadata），内含完整 `kernel2`（32 字节 slot marker + legacy uImage，长度固定 `0x380000`）、`openwrt` squashfs rootfs 以及按内核 CRC 生成的 512 字节 `vendor_header`；
- `*-initramfs.uImage`：U-Boot TFTP 使用的内存固件，legacy uImage，`Load/Entry = 0x42800040`；
- 编译中间目录中的内核 legacy uImage 也可用于 6.1 / 6.2 的手工恢复流程。

> **持久化启动依赖内嵌 boot initramfs**：U-Boot 默认传入 `root=/dev/mtdblock8 ro rootfstype=jffs2`，而 ZWRT 的 rootfs 实际在 `mtd9 openwrt`，因此 `kernel2` 内必须嵌入一个最小 `/init`。本仓库在 `include/kernel-defaults.mk` 中为 `zx279128s` 设置 `CONFIG_INITRAMFS_SOURCE=$(LINUX_DIR)/zx279128s-initramfs`，源目录为 `target/linux/zte/files/zx279128s-initramfs/`。该 `/init` 会挂载 `mtd9` squashfs、附加并挂载 `mtd10 rootfs_data` UBI overlay，然后 `switch_root` 到持久化系统。若缺少这段内嵌 initramfs，U-Boot 虽能校验并 `bootm` 新内核，但会停在 `VFS: Unable to mount root fs on unknown-block(31,8)` panic。

> 如需 Web 管理页，请在 `.config` 中勾选 LuCI / `luci-theme-design` 等包。注意 `mtd9 openwrt` 只有 8 MiB，`mtd9` 中的 squashfs rootfs 必须保持精简，大插件安装到 `/overlay`（`mtd10`，约 66 MiB）。

## 四、进入原厂 U-Boot

1. 关闭任何占用串口的终端或监听脚本。
2. 打开串口 `115200 8N1`，给设备上电；串口出现 `Press 1 means entering boot mode` 时立即发送 `1`。
3. 提示 `Please input bootmode password` 时输入：

   ```text
   5cE080@fyBD
   ```

4. 出现 `=>` 提示符后设置 U-Boot 网络（下列地址示例为 PC `192.168.10.128`、设备 `192.168.10.244`；也可改成同网段的其它地址）：

   ```text
   setenv ipaddr 192.168.10.244
   setenv serverip 192.168.10.128
   setenv netmask 255.255.255.0
   ping 192.168.10.128
   ```

   > 首次 `ping` 可能因 PHY 自协商尚未完成而失败，通常等待后重试一次即可看到 `is alive`。未看到 `is alive` 前不要执行 TFTP。

## 五、方式 A：先 TFTP 引导 RAM 固件（验证 / 临时使用）

把 `*-initramfs.uImage` 放入 TFTP 根目录，在 U-Boot 中执行：

```text
tftp 0x44000000 <你的镜像名>-initramfs.uImage
bootm 0x44000000
```

镜像头中的 `ih_load` / `ih_ep` 必须为 `0x42800040`（仓库板级配置已修正；旧脚本手工修正的产物也保持该值）。启动完成后：

- 串口直接进入 root shell（空密码）；
- 默认 LAN：`192.168.1.1/24`（`lan1` + `lan2` 桥接），WAN 默认 DHCP；
- PC 接到 LAN1 并设为 `192.168.1.100/24`，即可访问 `http://192.168.1.1` 或 `ssh root@192.168.1.1`；
- 重启即回到闪存上的系统，不保存任何 RAM 内修改。

> 如需在 RAM 固件中直接写 NAND，请跳到 6.2 节；不写 NAND 则不会改变闪存内容。

## 六、持久化写入 NAND

> [!IMPORTANT]
> 仓库现在已经自动生成单文件 `zwrt-zte-zx279128s-zte_zxhn-z500-squashfs-sysupgrade.bin`，日常升级请看 6.3 节（串口 `sysupgrade` 或 LuCI）。
> 6.1 / 6.2 仍保留用于**首次刷写**或**救砖恢复**；此时载荷必须由构建者按当前源码准备并核对哈希：
>
> | 载荷 | 约束 |
> | :--- | :--- |
> | `kernel2.bin` | 总长 `0x380000`（3.5 MiB）；开头为 32 字节 ZTE slot marker（前 4 字节 `33 33 33 33`），随后是 `Load/Entry = 0x40008000` 的 legacy uImage |
> | `vendor_header.bin` | `0x200` 字节；包含与 `kernel2.bin` 匹配的内核长度/CRC 等版本头字段，**不能与 kernel2 混用旧版** |
> | `openwrt.squashfs` | 不超过 `0x800000`（8 MiB），squashfs 根文件系统，开头 magic 为 `hsqs`（`0x73717368`） |
>
> 三个文件请提前校验 SHA256，并先备份设备上原有的 `mtd8` / `mtd9` / `mtd13`。以下命令中的文件名请替换为实际文件。

### 6.1 原厂 U-Boot 直接写 NAND（推荐首次刷写）

U-Boot 中 RAM 下载地址使用 `0x44000000`，回读校验地址使用 `0x45000000`。每步完成后再做下一步。

#### 1. 备份旧分区（强烈建议）

在 U-Boot 中读取并用 `md` / `cmp.b` 或串口日志留存；如 U-Boot 不支持上传，至少先保存 RAM 镜像并在首次启动后从 Linux 备份。至少确认以下分区内容未被误写：

```text
nand read 0x45000000 0x33e0000 0x200      # vendor_header
nand read 0x45000000 0x2000000 0x380000   # kernel2
nand read 0x45000000 0x3400000 0x682000   # openwrt（按实际根文件系统长度读取）
```

#### 2. 写 `kernel2`（mtd8，`0x2000000`）

```text
tftp 0x44000000 kernel2.bin
md 0x44000000 10                           # 确认开头为 33333333
nand erase 0x2000000 0x380000
nand write 0x44000000 0x2000000 0x380000
nand read 0x45000000 0x2000000 0x380000
cmp.b 0x44000000 0x45000000 0x380000       # 必须 0 difference
```

#### 3. 写 `vendor_header`（mtd13，`0x33e0000`）

```text
tftp 0x44000000 vendor_header.bin
nand erase 0x33e0000 0x200
nand write 0x44000000 0x33e0000 0x200
nand read 0x45000000 0x33e0000 0x200
cmp.b 0x44000000 0x45000000 0x200          # 必须 0 difference
```

#### 4. 写 `openwrt`（mtd9，`0x3400000`）

```text
tftp 0x44000000 openwrt.squashfs
md 0x44000000 4                            # 确认 squashfs magic 73717368
printenv filesize                          # 记下实际长度
nand erase 0x3400000 0x800000              # 擦除整个 8 MiB 分区
nand write 0x44000000 0x3400000 ${filesize}
nand read 0x45000000 0x3400000 ${filesize}
cmp.b 0x44000000 0x45000000 ${filesize}    # 必须 0 difference
```

#### 5. 启动

```text
reset
```

> `reset` 也可用 `reboot` 等价的 U-Boot 命令；若 `reset` 后仍进入原厂系统，重新进 U-Boot 检查 `kernel2` 写入和 `vendor_header` 是否匹配，不要反复盲写。
>
> 若替换了完全不同的内核准/长度，仅更新 `kernel2` 不够，必须同步更新匹配的 `vendor_header`；旧的 `vendor_header` 可能导致 U-Boot 校验不过而回到原厂启动项。

### 6.2 RAM 固件内流式 `nandwrite`（已实测）

适合已能通过第五节引导 RAM 固件的场景。先在 RAM 固件中确认分区：

```sh
cat /proc/mtd
ls -l /dev/mtd8 /dev/mtd9 /dev/mtd13
cat /sys/class/mtd/mtd8/name   # kernel2
cat /sys/class/mtd/mtd9/name   # openwrt
cat /sys/class/mtd/mtd13/name  # vendor_header
```

通过 SSH 从 PC 流式写入，不要把大文件先上传到 RAM 固件的 `/tmp`（约 10 MiB 即可能触发重启）：

```sh
# PC 端：空密码 SSH 若 OpenSSH 未自动走 none，可加 PreferredAuthentications=none
ssh -o PreferredAuthentications=none root@192.168.1.1 \
  "flash_erase /dev/mtd13 0 0 && nandwrite -p /dev/mtd13 -" < vendor_header.bin

ssh -o PreferredAuthentications=none root@192.168.1.1 \
  "flash_erase /dev/mtd8 0 0 && nandwrite -p /dev/mtd8 -" < kernel2.bin

ssh -o PreferredAuthentications=none root@192.168.1.1 \
  "flash_erase /dev/mtd9 0 0 && nandwrite -p /dev/mtd9 -" < openwrt.squashfs
```

回读校验（在 RAM 固件中执行或再把数据拉回 PC 算 SHA256）：

```sh
sha256sum /dev/mtd13
sha256sum /dev/mtd8
sha256sum /dev/mtd9
```

注意：

- 只允许擦写 `mtd13`、`mtd8`、`mtd9`；`mtd1`、`mtd6`、`mtd11`、`mtd12` 严禁操作。
- `nandwrite -p` 会把剩余擦除块填充为 `0xff`；`mtd13` 只写前 `0x200` 字节，分区大小为 128 KiB 属于正常。
- 写入完成后从串口执行 `reboot`（或 `reboot -f`），设备应从 `kernel2` 启动新系统；无需外部断电上电。

### 6.3 单文件 `squashfs-sysupgrade.bin`（串口 `sysupgrade` / LuCI）

板级配置已接入单文件升级，产物为 `bin/targets/zx279128/generic/zwrt-zte-zx279128s-zte_zxhn-z500-squashfs-sysupgrade.bin`，本质是标准 OpenWrt sysupgrade tar（尾部另由 `append-metadata` 追加 fwtool 元数据），目录 `sysupgrade-zte_zxhn-z500/` 内包含：

| 文件 | 内容 / 写入目标 |
| :--- | :--- |
| `CONTROL` | `BOARD=zte_zxhn-z500` |
| `kernel` | 完整 `kernel2` 载荷（`0x380000` 字节：32 字节 slot marker + legacy uImage + `0xff` 填充），写入 `mtd8 kernel2` |
| `root` | squashfs 根文件系统（不超过 `0x800000`），写入 `mtd9 openwrt` |
| `vendor_header` | 512 字节版本头，写入 `mtd13 vendor_header`（仅前 `0x200` 字节有效） |

打包与校验规则（`target/linux/zte/mkfw/zx279128s-mkfw.py`）：

- `kernel` 开头的 uImage 必须为 `Load/Entry = 0x40008000` 的 legacy uImage，长度不超过 `0x37fdcc`。
- `vendor_header` 以原机 stock 头部为模板，动态写入 `crc32(kernel2[0x20 : 0x20 + 0x37fdcc])` 到 `+0x3c`，并重算 `+0xa4`（头部前 `0xa4` 字节 CRC）与 `+0x1fc`（头部前 `0x1fc` 字节 CRC）。
- `platform.sh` 刷写前会检查 14 个 MTD 的布局、三个目标分区的偏移/大小/可写标志、tar 完整性、`CONTROL`、kernel2 长度与两处 magic、rootfs 类型/大小、vendor_header 大小/magic/CRC 长度字段。

刷写顺序与保护：

1. 先擦写 `mtd9 openwrt`，再擦写 `mtd8 kernel2`，最后擦写 `mtd13 vendor_header`；
2. 每一段都执行 `flash_erase` → `nandwrite -p` → `nanddump` 读取并比对 SHA256，失败最多重试 3 次；
3. **绝不写** `mtd1 Bootloader`、`mtd6 kernel1`、`mtd11 slot_c`、`mtd12 slot_b`，也不触碰 `mtd10 rootfs_data`；
4. 如果在写入中途失败，脚本会停留在串口 shell 而不会自动重启，避免半写状态被误判为启动失败；此时不要直接断电，按串口提示处理。

升级方法：

- **LuCI**：进入“系统 → 备份/升级 → 刷写新固件”，上传 `zwrt-zte-zx279128s-zte_zxhn-z500-squashfs-sysupgrade.bin`，按页面提示执行即可。
- **串口 / SSH**：先将镜像传到设备 `/tmp`（如 `scp`），再执行：

  ```sh
  sysupgrade -T /tmp/zwrt-zte-zx279128s-zte_zxhn-z500-squashfs-sysupgrade.bin
  sysupgrade /tmp/zwrt-zte-zx279128s-zte_zxhn-z500-squashfs-sysupgrade.bin
  ```

  `-T` 只做镜像与平台合法性检查，不写 flash；确认通过后再执行第二条。升级成功后 `sysupgrade` 会自动卸载并重启，无需手动断电上电。

> 说明：单文件升级不擦除 `mtd10 rootfs_data`，因此 `/overlay` 中已安装的插件与配置会继续保留。如需恢复默认配置，升级后执行 `firstboot` 或按需清理 overlay。

**真机验证记录（2026-12-21，验证镜像 SHA-256 `ae47473832b431427f7e3b041f4a86ab775f4cb5bf3581f20cc105d654676551`）：**

1. U-Boot 通过 TFTP 引导 RAM initramfs，在 RAM 固件中执行 `sysupgrade -T` 通过（RC=0）后用 `sysupgrade` 刷入单文件镜像；
2. `platform.sh` 依次完成 `mtd9 openwrt`（7,118,478 B）、`mtd8 kernel2`（3,670,016 B）与 `mtd13 vendor_header` 的擦写及回读 SHA256 校验，重启后 `kernel2` 内嵌 `/init` 自动挂载持久化系统，串口可见 `zwrt-init: attach mtd10 OK`、`overlay on tmpfs`、`switching root` 以及 `procd` 启动；
3. 在持久化 ZWRT 中再次下载同一单文件镜像并执行 `sysupgrade`，二次升级后仍从 `mtd8 kernel2` 启动，挂载 `/dev/mtdblock9` squashfs 与 `/dev/ubi0_0` UBIFS overlay，测试文件 `/etc/z500-persist-marker` 和 `/etc/config/network` 的 SHA256 均保持不变。

## 七、首次启动与验收

启动后串口进入 root shell，检查：

```sh
uname -a
cat /proc/mtd
ip -4 addr show
cat /sys/kernel/debug/92000000.ethernet/dma_state
dmesg | grep -E 'spi-nand|zx279128s|zx-qspi|flow' | tail -n 40
```

预期：

- `Linux ZWRT ... armv7l`；
- SPI-NAND 识别为 `Winbond W25N01GV` 128 MiB，分区表包含 `kernel2` / `openwrt` / `rootfs_data` / `vendor_header`；
- `wan`、`lan1`、`lan2` 存在，链路 1000Mbps；
- 默认 LAN `192.168.1.1/24`，WAN 默认 DHCP；
- 路由模式下 `nft_flow_offload` / PPE 计数增长（桥接模式不建三层流表时计数为 0 属正常）。

## 八、回滚与救砖

1. **保留原厂启动能力**：只要不写 `mtd1` 与 `mtd6`，原厂 U-Boot 和原厂 `kernel1` 就仍在；新版启动失败时可从串口进入 U-Boot，重新 TFTP 引导 RAM `initramfs.uImage`。
2. **恢复旧 ZWRT / 原厂数据**：将刷写前备份的 `mtd8`、`mtd9`、`mtd13` 原样写回对应分区（U-Boot 方式或 RAM 固件流式方式均可），再 `reset`。
3. **不要混用载荷**：`kernel2` 与 `vendor_header` 必须成对匹配；只恢复其中一个可能导致 U-Boot 拒绝引导或启动失败。
4. **`rootfs_data` 是可清空边界**：清除 `mtd10` 会丢失 overlay 中安装的插件和配置，基础 `openwrt` 镜像仍在 `mtd9`。
5. **单文件升级中途断电**：写入顺序为 `openwrt → kernel2 → vendor_header`。在 `vendor_header` 写入前断电时，旧头部与新 `kernel2` 的 CRC 不匹配，U-Boot 通常拒绝新槽并回退；重新按 6.3 刷写或恢复备份即可，不要反复盲写。

## 九、已知限制

- MT7613BE / MT7603E 无线驱动已编入内核与镜像，但尚未完成真机无线验证。
- 无物理 USB；`slot_b` / `slot_c` 暂未启用，不作恢复路径依赖。
- 单文件 `sysupgrade` 只写 `mtd8 kernel2` / `mtd9 openwrt` / `mtd13 vendor_header`，不擦除 `mtd10 rootfs_data`；因此不能通过升级勾选“不保留配置”来清空 overlay，需要重置时请在升级后执行 `firstboot`。
- 8 MiB `mtd9` 空间有限；LuCI、`prplmesh` 等较大组件建议安装或放到 `mtd10` overlay。
- 修改内核配置或 DTB 后需要重新编译单文件镜像；不要沿用旧 `vendor_header`（打包脚本会自动生成匹配的新头部）。