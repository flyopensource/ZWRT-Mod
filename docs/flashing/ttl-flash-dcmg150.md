# CMDC DCMG150 TTL 刷机教程

- **适用机型**：CMDC DCMG150（Combo PON + FTTR 下行 + MT7916 Wi-Fi 6 网关）
- **Target Profile**：`cmdc_dcmg150`
- **硬件规格**：`ZX279133`（双核 A53 @ 1 GHz）、512 MiB DDR、256 MiB 并行 Denali NAND（Toshiba `TC58BVG1S3HTA00`，128 KiB 擦除块 / 2 KiB 页 / 64 B OOB，ECC step 512 / 4 bit）、Combo PON（GPON / XG-PON，双 BOSA）+ 1× 2.5G (`Motorcomm YT8821` @ MDIO1 PHY5，挂 `ZX279201A` 伴随桥) + 3× 1G + FTTR 下行 mini-OLT (`UX3326C`) + 16-bit 面板移位 LED + MT7916 Wi-Fi 6
- **引导特点**：**`zxboot-ubi` 零环境变量修改方案**。原厂 `zxboot` 读取 `others+0x400000` 的 `ZXICVID`（SOFT VID）拼出 `#conf@<id>` 选中纯 FIT 配置节点。本机实测 `ZXIC SOFT VID: 0x02080002`（U-Boot 同时打印 `the phy_id is 0x2080002`），FIT 内已生成 `conf@02080002` / `conf@2080002` 及 `conf@133` 回退节点。

> [!IMPORTANT]
> **当前主线构建状态（`IMAGES :=`）**：为保障刷机安全，`cmdc_dcmg150.mk` 当前默认**仅编译产出 `initramfs.itb` 内存引导包**，暂缓默认产出 `squashfs-sysupgrade.bin`，待真机完整持久化升级、回退与 `zwrt-ppu-selftest` 报告确认后放开。下述持久化步骤供本地取消 `IMAGES :=` 验证时参考。

> [!NOTE]
> DCMG150 的 2.5G 与 FTTR 硬件按 **ZTE G7615AV5** 同构：`Motorcomm YT8821`（C45，PHY ID `0x4f51ea19`）位于 MDIO1 PHY5，挂在 `ZX279201A` 伴随桥的 RJ45 XMAC3（2500BASE-X），伴随桥经 SSP0 接入 SoC、innerport XMAC0 走 10GBASE-R；下行 FTTR 由 `UX3326C`（gpio0.9/0.10，`zte-fttrd`）驱动。早期"直连 XMAC0/XPCS0、无伴随桥"的假设已被原厂 U-Boot 日志（`zx279201 outerphy_name:[phy_YT8821] ... outerphy_address:[5]`）推翻，本 profile 已按伴随桥方案修正。GPON 上行 BOSA 为 `ZX279511`（主 `i2c-pon` 总线 0x51），`UX3326C` 只负责 FTTR 下行。

---

## 一、所需固件文件

| 用途 | 文件名 |
| :--- | :--- |
| **1. 内存引导包**（放进 TFTP 目录） | `zwrt-zte-zx279133-cmdc_dcmg150-initramfs.itb` |
| **2. 正式持久化包**（在内存版中刷入） | `zwrt-zte-zx279133-cmdc_dcmg150-squashfs-sysupgrade.bin` |

> 早期分支的产物前缀为 `immortalwrt-`，与 `zwrt-` 内容等价，按实际文件名替换即可。

---

## 二、硬件连接与网络准备

1. **TTL 串口接线**：`3.3V` USB-TTL（严禁接 `VCC`），参数 **`115200 8N1`**，流控 `None`。
2. **电脑网络配置**：静态 IP `192.168.1.100/24`（网关 `192.168.1.1`），启动 TFTP 服务端并放行 UDP 69 端口。
3. **网口连接**：使用网线连接电脑与光猫 2.5G 网口；若 U-Boot 下该口无响应，可依次尝试其他 LAN 口。

> [!NOTE]
> 登录横幅为 `U-Boot 2021.01 (May 06 2026 - 09:24:01 +0800), Build: jenkins-FTTR-dcmgxxx_2441135-50919-2`；如中断键位不同，可尝试通电连按回车 / 空格 / `Ctrl+C` 并结合 `printenv` 确认默认网口与 IP。

---

## 三、TTL + TFTP 刷机步骤

### 第 1 步：中断进入 U-Boot 并 TFTP 引导内存版

进入 U-Boot 提示符后，确认或临时设置 IP（无需 `saveenv`），加载 `initramfs.itb`：

```text
setenv ipaddr 192.168.1.1
setenv serverip 192.168.1.100
tftpboot 0x88000000 zwrt-zte-zx279133-cmdc_dcmg150-initramfs.itb
bootm 0x88000000
```

*(注：`bootm 0x88000000` 命中 FIT 默认配置节点，各节点内核/设备树完全相同，任意 SOFT VID 的机器均可引导；若需显式指定，可按开机日志中的 `ZXIC SOFT VID` 拼 `#conf@%08x`，本机为 `bootm 0x88000000#conf@02080002`。)*

### 第 2 步：备份原厂只读与校准分区

进入内存版（`http://192.168.1.1`，`root` 无密码）后，先用 `cat /proc/mtd` 核对分区，并备份 `boot`、`others`、`parameter tags`、`security_plugin`、`GN25L95_datas`。

> [!WARNING]
> 本批 NAND 已发现坏块 `1536` / `1537`（落在原厂 `plugin_data` 内，已被回收进 UBI）。UBI 会自动标记并跳过坏块，但刷机前仍建议完整备份，且**不要**手工擦除这两个块。

### 第 3 步：刷入正式持久化固件

通过 LuCI（**系统 → 备份与升级**，取消勾选"保留配置"）或命令行刷写：

```bash
sysupgrade -n /tmp/zwrt-zte-zx279133-cmdc_dcmg150-squashfs-sysupgrade.bin
```

升级脚本自动写入 `kernel1`（`32 MiB @ 0x02200000`，DCMG150 专属 zxboot 头布局）并建立 `185 MiB` 跨段拼接 UBI（`ubiconcat0` `32M @ 0x00200000` + `ubiconcat1` `153M @ 0x04c00000`）。重启后串口出现 `search kernel0 image failed` 属正常现象，原厂 `zxboot` 会自动从 `kernel1` 启动正式系统。

---

## 四、防变砖红线（严禁擦除的只读分区）

| 分区名 | 起始偏移 | 大小 | 说明 |
| :--- | :--- | :--- | :--- |
| `boot` | `0x00000000` | `2 MiB` | 原厂 U-Boot（RO） |
| `others` | `0x04200000` | `6 MiB` | 原样保留，含 `ZXICVID` SOFT VID `0x02080002`（决定 `zxboot` 配置节点）与尾部 `PerformanceTest` profile 字符串（RO） |
| `parameter tags` | `0x04800000` | `4 MiB` | MAC / SN / 出厂参数、原厂 MT7916 EEPROM 备份 `MT7916_EEPROM_bak.bin`（RO） |
| `security_plugin` | `0x0e500000` | `16 MiB` | 原厂安全插件（RO） |
| `GN25L95_datas` | `0x0f500000` | `1 MiB` | 光模块校准数据 `GN25L95_datas/ZX279511.ini`（GPON）+ `GN28L95_datas/UX3361.ini`（XG-PON）（RO） |
| `caldata` | `0x0f600000` | `256 KiB` | 原厂分区表未列出的尾部空白区，存放 MT7916 EEPROM，`sysupgrade` 写入（RW） |
| *(未描述)* | `0x0f640000` | `9.75 MiB` | 尾部剩余空间，保持原样，不要写入 |

原厂 `whole` 分区是全片别名，不是可用 MTD 描述；U-Boot `mtdparts` 中的名字与 Linux DTS 并不一一对应，**严禁跨机型套用擦写命令**。

---

## 五、GPON 光模块校准数据说明

DCMG150 是双 BOSA Combo PON：GPON 上行 BOSA 只有 `ZX279511`（GN25L95 类，1310 nm TX / 1490 nm RX），位于主 `i2c-pon` 总线 `0x51`；`UX3326C` 只负责 FTTR 下行，由 `zte-fttrd` 用 `bob_ux3326.bin` 校准，与 GPON 上行无关。原厂 GPON 注册成功路径（`UpModeInfo=0x10008`、`up_mode=0x8`）在 U-Boot 阶段就把 `ZX279511` 判为 MCU 模式、写整表校准。

`zte-pon-calibrate` 在 GPON 模式下读取 `GN25L95_datas/ZX279511.ini`，写入 `ZX279511` 的**原生寄存器页**：

| 段 | 页 | 寄存器范围 |
| :--- | :--- | :--- |
| `[A2]` | `0x80` | `0x00..0x7a` + `0x80..0xff`（含实时 DDM `0x60..0x69`） |
| `[BiasLUT]` | `0x04` | `0x80..0xe8` |
| `[MODLUT]` | `0x05` | `0x80..0xe8` |
| `[APDLUT]` | `0x06` | `0x80..0xe8` |
| `[A2_LUT3]` | `0x02` | `0x80..0xdc` |

`0x7b..0x7f` 是密码/页选寄存器，不作为数据写。不要把 `UX3361.ini` 当作 GPON 侧校准源——`UX3361` 只用于 XG-PON 路径。

> [!IMPORTANT]
> 早期版本把 LUT 写进 UX 风格的 `0x81..0x84` 页，但这颗 GN25L95 类 ZX279511 的这些页只读、写入静默丢失（`apd_lut_head` 恒为 `ff ff ff ff`），导致始终无收光。正确写法是原生页 `0x02/0x04/0x05/0x06`（即上表），此为实机验证的修复。

校准回显 `/var/run/zte-pon-calib.state` 关键字段：`calib_bus=0`、`calib_chip=ZX279511`、`calib_status=applied`、`calib_bytes≈699`，且 `apd_lut_head` 不再是 `ff ff ff ff`（应为 ini 里的 `65 99 66 xx`）。若仍显示 `calib_chip=UX3361`、`calib_bytes=870`，说明校准写到了主 XG-PON BOSA，光路未切到 GPON 侧。

刷机后验证：设 `uci set pon.main.mode=gpon && uci commit pon && reboot`，确认 DDM 出现收光功率、`gpon_rx_st` BIT(4)=0（PSync 锁定）、PLOAM/OMCI 计数增长、ONU 进入 O5。DTS 中 `zte,gpon-ben-polarity-high` 对应原厂 `set gpon polar ben 1`（PON ASIC `0x980ec` BIT(0)=1），`zte,gpon-serdes-a0 = <0x55555555>` 触发 `dt-gpon-a0` 长等待序列，两者均为纯 GPON OLT 注册所需。

---

## 六、2.5G 口排障要点

若刷机后 2.5G 口不亮 / 无链路，按以下顺序核对：

1. 确认加载的是本 profile 的 DTS：`cat /proc/device-tree/model` 应为 `CMDC DCMG150`。
2. 确认伴随桥与 PHY：`dmesg | grep zx279201` 应有 `ethernet-switch@0` probe 日志；`ls /sys/bus/mdio_bus/devices/` 应出现 `14f02000:05`（YT8821 @ MDIO1 PHY5）。
3. 确认 2.5G 网口由伴随桥注册：`ip -s link show lan1` 应存在且 RX/TX 计数增长，`/sys/class/net/lan1/phydev/driver/name` 为 YT8821；SoC 侧 `eth0` 为到伴随桥的 10GBASE-R 通道（`phy-mode=10gbase-r` + fixed-link 10000M）。
4. 若 `lan1` link up 但 DHCP 无租约，检查伴随桥 companion-lan 绑定（`zte,companion-lan=<&zx201_lan>`）与 `kmod-zte-zx279201` 是否装入；sysfs `ethernet_links` 可看伴随桥内部 link。
5. 若以上都对但链路仍不上，检查 U-Boot 是否报告 `outerphy_mode:[5]`；若报告其他值，说明这批硬件用了不同 PHY 地址，请反馈日志以便调整。

---

## 七、Wi-Fi 6（mt76）校准数据说明

本 profile 默认使用开源 `mt76`（`kmod-mt7915e` + `kmod-mt7916-firmware` + `wpad-openssl`）。DCMG150 没有独立的 `wlan` MTD：原厂 `wlan` 分区（`0x05800000`，4 MiB）被折叠进 `ubiconcat1`，原厂 EEPROM 另有一份 `MT7916_EEPROM_bak.bin` 备份在只读的 `parameter tags` 分区。`zte-wlan-caldata` 由 firmware hotplug（`11-mt7916-caldata`）在 mt76 请求 EEPROM 时**只读触发**：先查 `wlan` MTD，找不到则全 MTD 扫描，按 MT7916 EEPROM magic / JFFS2 节点校验并从 `caldata`/`parameter tags` 提取本机校准数据，生成：

- `/lib/firmware/mt7916_eeprom.bin`（4 KiB，mt76 使用）
- `/lib/firmware/mediatek/mt7916_eeprom.bin`
- `/lib/firmware/MT7916_EEPROM.bin`（完整 EEPROM）

为彻底摆脱 `-n` 与 UBI 覆盖问题，固件使用原厂分区表未列出的尾部区域作为 `caldata`（`256 KiB @ 0x0f600000`）：

- 该区域在所有原厂分区之外，U-Boot 与 sysupgrade 都不会读取或擦写；`others` 保持原厂完整 6 MiB，**回刷原厂固件时所有原厂分区不变**；
- `sysupgrade` 前把当前可用的 4 KiB EEPROM 写入 `/dev/mtd` 的 `caldata` 分区；
- 提取时优先从 `wlan` MTD 读取，缺失时全 MTD 扫描命中 `caldata` 或 `parameter tags` 的 `MT7916_EEPROM_bak.bin`；
- 由于 `caldata` 不属于 UBI/kernel/boot，`sysupgrade -n` 不会擦除它。

若 `iw dev` 为空且内核日志出现 `eeprom load fail`，检查 `dmesg | grep zte-wlan-caldata` 与 `/tmp/zte-wlan/` 下的提取文件。

---

## 八、FTTR 下行（mini-OLT）说明

DCMG150 配备与 G7615AV5 同构的 FTTR 下行光：`ZX279201A` 伴随桥的 mini-OLT（`zte,miniolt-enable`），`UX3326C` BOSA 位于 gpio0.9/0.10 的 `i2c-gpon-bob` 总线、由 ZX279201 GPIO6 复位。固件默认装入 `zte-fttrd` + `luci-app-zte-fttr`，由 `zte-fttrd` 用 `bob_ux3326.bin` 完成 `UX3326C` 校准并接管 FTTR 通道（DTS 中 `port@2` 设为 `disabled`，由 fttrd 按需启用）。注意 `UX3326C` 是 FTTR 下行激光，**不是**第二颗 GPON 上行 BOSA；GPON 校准路径不会写入它。

---

## 九、已知问题

1. **CPU PWM 调压不可用**：原厂 DCMG150 DTB 中 `regulator@cpu (vcc0v8_a53)` 为 `status="disabled"`，该板不使用 PWM 调压、CPU 固定 1 GHz 正常启动。而 ZWRT 继承的 PWM 引脚（`p0-13`、`p0-8`、`p0-9`）与 dual-BoB 光路物理复用：
   - `p0-13 (gpio0.14)` → GPON 光路 2:1 SerDes MUX（`gpon-mux-gpios`）
   - `p0-8  (gpio0.9)`  → GPON BOSA I2C1 SCL
   - `p0-9  (gpio0.10)` → GPON BOSA I2C1 SDA

   若 PWM 驱动占用这些引脚，strict pinmux 会拒绝 PON 的 MUX/I2C GPIO 请求（`-EINVAL`，曾导致"驱动未就绪"、`/dev/zte-pon` 不存在）。因此本 DTS 直接 `&pwm { status = "disabled"; }`，与已验证的原厂 combo-PON 板 G7715V5 一致。**影响**：CPU 无 DVFS/动态调压，固定在 1 GHz（功能正常、无性能问题），`pwm` 相关 sysfs 节点不可用。这是保留 GPON 光路的必要取舍。

2. **面板指示灯熄灭（wlan / pon / los / net / fttr）**：原厂 DCMG150 使用移位寄存器面板灯（`zte,zx279133-led-sr`，data/clock/latch = gpio1.7/10/11）。但 `gpio1.7`（LED data）与 ZWRT 的 GPON 发射使能 `gpon-txp-gpios`（TX-ENABLE）物理复用同一引脚，两者无法同时拥有：
   - 启用 `panel_leds` 会让 LED 驱动占用 gpio1.7，`gpon-txp` 申请失败（`-EBUSY`），GPON 激光熄灭（在 505c296 之后每一版固件上复现）；
   - 优先保证发光，故本 DTS 将 `panel_leds` 设为 `status="disabled"`，把 gpio1.7 交还 `gpon-txp-gpios`——这正是 505c296 上实测出光（O5、TX +2.49 dBm）的配置。

   **影响**：面板 PON/LOS/WLAN/NET/FTTR 指示灯全程熄灭；**电源灯与网口 LED 不受影响**（由硬件 / PHY 直接驱动，不走移位寄存器）。实时状态请以 LuCI / `zte-ponctl status` 为准。要同时点亮面板灯并保留发光，需要硬件层把 TX-EN 与 LED data 分离到不同 GPIO（或加隔离电路），无法通过软件解决。

> [!NOTE]
> 上述两项均为"优先保证 GPON 发光"的已知取舍，不影响 PON 注册、2.5G / FTTR / Wi-Fi 等核心功能。若后续有硬件改版或需要牺牲发光换取面板灯，可在 DTS 中分别恢复 `&pwm`/`panel_leds`（并相应移除冲突的 GPIO 占用），但需重新实机验证光路。
