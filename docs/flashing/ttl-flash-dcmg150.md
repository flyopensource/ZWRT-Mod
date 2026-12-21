# CMDC DCMG150 TTL 刷机教程

- **适用机型**：CMDC DCMG150（Combo PON + FTTR 下行 + MT7916 Wi-Fi 6 网关）
- **Target Profile**：`cmdc_dcmg150`
- **硬件规格**：`ZX279133`（双核 A53 @ 1 GHz）、512 MiB DDR、256 MiB 并行 Denali NAND（Toshiba `TC58BVG1S3HTA00`，128 KiB 擦除块 / 2 KiB 页 / 64 B OOB，ECC step 512 / 4 bit）、Combo PON（GPON / XG-PON，双 BOSA）+ 1× 2.5G (`Motorcomm YT8821` @ MDIO1 PHY5，挂 `ZX279201A` 伴随桥) + 3× 1G + FTTR 下行 mini-OLT (`UX3326C`) + 独立 GPIO 面板灯（见第九节） + MT7916 Wi-Fi 6
- **引导特点**：**`zxboot-ubi` 零环境变量修改方案**。原厂 `zxboot` 读取 `others+0x400000` 的 `ZXICVID`（SOFT VID）拼出 `#conf@<id>` 选中纯 FIT 配置节点。本机实测 `ZXIC SOFT VID: 0x02080002`（U-Boot 同时打印 `the phy_id is 0x2080002`），FIT 内已生成 `conf@02080002` / `conf@2080002` 及 `conf@133` 回退节点。

> [!IMPORTANT]
> **当前主线构建状态（`IMAGES :=`）**：为保障刷机安全，`cmdc_dcmg150.mk` 当前默认**仅编译产出 `initramfs.itb` 内存引导包**，暂缓默认产出 `squashfs-sysupgrade.bin`，待真机完整持久化升级、回退与 `zwrt-ppu-selftest` 报告确认后放开。本版 DTS 同时将内核槽和 UBI 标为只读。旧布局用户请先阅读第四节，不要跨布局升级。

> [!NOTE]
> 本版 DTS 参考 **ZTE G7615AV5** 描述 2.5G 和 FTTR 硬件：`Motorcomm YT8821`（C45，PHY ID `0x4f51ea19`）位于 MDIO1 PHY5，挂在 `ZX279201A` 伴随桥的 RJ45 XMAC3（2500BASE-X），伴随桥经 SSP0 接入 SoC、innerport XMAC0 走 10GBASE-R；下行 FTTR 由 `UX3326C`（gpio0.9/0.10，`zte-fttrd`）驱动。早期"直连 XMAC0/XPCS0、无伴随桥"的假设已被原厂 U-Boot 日志（`zx279201 outerphy_name:[phy_YT8821] ... outerphy_address:[5]`）推翻，本 profile 已按伴随桥方案修正。GPON 上行 BOSA 为 `ZX279511`（主 `i2c-pon` 总线 0x51），`UX3326C` 只负责 FTTR 下行。

---

## 一、所需固件文件

| 用途 | 文件名 |
| :--- | :--- |
| **1. 内存引导包**（放进 TFTP 目录） | `zwrt-zte-zx279133-cmdc_dcmg150-initramfs.itb` |

> 请核对构建来源、目标机型和校验和。不能仅凭文件名前缀判断不同分支的镜像或分区布局是否兼容。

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

### 第 2 步　核对分区并保存备份

进入内存版后用 `cat /proc/mtd` 核对分区。核对物理偏移时还需查看对应的 DTS 和 `/sys/class/mtd/mtd*/offset`（如有）。确认 `kernel1`、`ubiconcat0`、`ubiconcat1` 和 `ubi` 的 MTD 标志没有写权限。若实际结果不同，请停止操作并记录内核日志。

一台样机的 NAND 坏块 1536 和 1537 位于原厂 `plugin_data` 范围。坏块位置因设备而异。请保留坏块标记，在任何持久化实验前按原厂物理范围完整备份，核对备份和恢复入口。不要将 `initramfs.itb` 用作升级包。

## 四、185 MiB 分区布局和兼容性

两种布局都使用原厂 `kernel0` 所在的 32 MiB 作为第一段，`kernel1` 仍位于 `0x02200000`。第二段均为 153 MiB，物理范围相差 16 MiB。下表的结束地址不包含在区间中。

| 布局 | 第二段开始 | 第二段结束 | 涉及的原厂数据 |
| --- | --- | --- | --- |
| 旧版 | `0x04c00000` | `0x0e500000` | 包含 usercfg、middleware、wlan，保留 security_plugin |
| 本版 | `0x05c00000` | `0x0f500000` | 包含 phoneapp0/1、osgi0/1、plugin_data、security_plugin，保留 usercfg、middleware、wlan |

**不支持跨布局直接升级。** 本版将 `security_plugin` 纳入第二段，今后若写入会破坏该区原厂数据。曾在旧布局写入 UBI 的设备也不会因切换 DTS 而恢复原厂 `wlan`。板名、总容量和镜像检查结果都不足以证明物理布局匹配。旧版系统无法识别本版新增的只读约束。请勿强制刷入或混用两版的内核及 UBI。

当前仅提供 RAM 版。`IMAGES :=` 控制产物，DTS 的 `read-only` 约束相应 MTD 分区。两者均不能替代备份。开放持久化前还需验证布局识别、旧版拒绝或迁移、再次升级和写入后的原厂恢复。

| 分区名 | 起始偏移 | 大小 | 说明 |
| :--- | :--- | :--- | :--- |
| `boot` | `0x00000000` | `2 MiB` | 原厂 U-Boot（RO） |
| `ubiconcat0` | `0x00200000` | 32 MiB | 第一段，原厂 kernel0（RO） |
| `kernel1` | `0x02200000` | 32 MiB | 内核槽（RO） |
| `others` | `0x04200000` | `6 MiB` | 原样保留，含 `ZXICVID` SOFT VID `0x02080002`（决定 `zxboot` 配置节点）与尾部 `PerformanceTest` profile 字符串（RO） |
| `parameter tags` | `0x04800000` | `4 MiB` | MAC / SN / 出厂参数、原厂 MT7916 EEPROM 备份 `MT7916_EEPROM_bak.bin`（RO） |
| `usercfg` | `0x04c00000` | 8 MiB | 原厂配置（RO） |
| `middleware` | `0x05400000` | 4 MiB | 原厂中间件（RO） |
| `wlan` | `0x05800000` | 4 MiB | 原厂无线校准（RO） |
| `ubiconcat1` | `0x05c00000` | 153 MiB | 第二段，包含原厂安全插件（RO） |
| `GN25L95_datas` | `0x0f500000` | 1 MiB | 光模块校准数据（RO） |
| 未映射 | `0x0f600000` | 10 MiB | 保持原样，不创建可写 caldata |

原厂 `whole` 分区是全片别名，不是可用 MTD 描述；U-Boot `mtdparts` 中的名字与 Linux DTS 并不一一对应，**严禁跨机型套用擦写命令**。

---

## 五、GPON 序列号与光模块校准数据

样机的工厂 tag 512 为条码，tag 2176 为四字符厂商标识。DTS 通过 `/soc/bdinfo@0/zte,vssn-pad-trailing-zero` 声明短 VSSN 格式。只有 tag 2177 恰好是七个十六进制字符时，工具才在右侧补一个 0。例如合成值 `aB12ef3` 补为 `aB12ef30`。合法的十二字符 tag 512 仍优先。已有工厂缓存不会自动改写，验证时请区分首次解析和缓存命中。不要公开实际 SN 或原始工厂参数。

> [!NOTE]
> 一台 V1 样机上，GPIO0.7/0.8 接 GPON ZX279511，GPIO0.9/0.10 接 XG-PON UX3361 及下行 UX3326。两条总线上均有地址 `0x51`。请按引脚及芯片特征核对目标，不能只看总线序号或地址。本次未更改 PON 路由或校准写入流程。下文中的注册状态和校准回显来自既有记录，不能证明新批次的光路已通过验收。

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

本版用主 SoC GPIO1.6 复位 ZX279201 伴随芯片，低有效，保持一秒，释放后再等一秒。该时序在样机实验版中可用，尚未测得最短等待时间。请分别检查 SPI 读通路、伴随芯片内部链路和外部网线协商。内部 2500BASE-X 锁定不能证明铜口已经协商到 2.5 Gbit/s。

若刷机后 2.5G 口不亮 / 无链路，按以下顺序核对：

1. 确认加载的是本 profile 的 DTS：`cat /proc/device-tree/model` 应为 `CMDC DCMG150`。
2. 确认伴随桥与 PHY：`dmesg | grep zx279201` 应有 `ethernet-switch@0` probe 日志；`ls /sys/bus/mdio_bus/devices/` 应出现 `14f02000:05`（YT8821 @ MDIO1 PHY5）。
3. 确认 2.5G 网口由伴随桥注册：`ip -s link show lan1` 应存在且 RX/TX 计数增长，`/sys/class/net/lan1/phydev/driver/name` 为 YT8821；SoC 侧 `eth0` 为到伴随桥的 10GBASE-R 通道（`phy-mode=10gbase-r` + fixed-link 10000M）。
4. 若 `lan1` link up 但 DHCP 无租约，检查伴随桥 companion-lan 绑定（`zte,companion-lan=<&zx201_lan>`）与 `kmod-zte-zx279201` 是否装入；sysfs `ethernet_links` 可看伴随桥内部 link。
5. 若以上都对但链路仍不上，检查 U-Boot 是否报告 `outerphy_mode:[5]`；若报告其他值，说明这批硬件用了不同 PHY 地址，请反馈日志以便调整。

---

## 七、Wi-Fi 6（mt76）校准数据说明

本 profile 使用开源 `mt76`。原厂 `wlan` 位于 `0x05800000`，大小 4 MiB。本版为该范围单独保留只读分区。请在改动分区前保存原厂无线校准及 `parameter tags` 中的本机备份。

启动时，`86_zte_wlan_caldata` 检测到 MT7916 后，尝试将 4 KiB EEPROM 准备到 `/tmp/zte-wlan/mt7916_eeprom.bin`，并通过 `/lib/firmware/mediatek/mt7916_eeprom.bin` 提供给驱动。未指定输入文件时，`zte-wlan-caldata` 按以下 MTD 名称顺序查找可用数据。

1. `wlan`
2. `wlan_ext`
3. `usercfg`
4. `caldata`
5. `parameter tags`

提取器支持 JFFS2 中的 `MT7916_EEPROM_bak.bin`。分区存在不代表其中有有效 EEPROM。当前 `platform.sh` 没有在升级前将 EEPROM 自动保存到 `caldata` 的步骤，`sysupgrade -n` 也不提供此保证。

可用 `dmesg | grep zte-wlan-caldata` 核对实际来源，用 `wc -c /tmp/zte-wlan/mt7916_eeprom.bin` 检查长度。若 debugfs 可用，再逐个比较两个 PHY 的 `mt76/eeprom` 与上述文件。不要仅凭一条 `eeprom load fail` 日志判定最终使用了哪份校准。反馈时请脱敏 MAC，不要附上原始 EEPROM。

---

## 八、FTTR 下行（mini-OLT）说明

本版 DTS 将 UX3326C 下行光模块接到 GPIO0.9/0.10 总线，指定 ZX279201 GPIO6 复位，`port@2` 默认禁用。软件包包含 `zte-fttrd` 和 `luci-app-zte-fttr`。一台 V1 样机的原厂资料另指向主 SoC GPIO1.10，复位接线仍需确认。两者都不同于复位 ZX279201 本身的主 SoC GPIO1.6。

该样机的原厂 `GN28L95_datas/UX3326.ini` 与 `parameter tags` 内的备份一致。实验版关闭 FTTR 时，热启动读回的 40 项均与原厂表相同，断电重启后只有 14 项相同。这里只比较静态值，无法据此判断复位是否正确或校准是否完成。本次未更换运行时校准源，也未验证下行终端转发。

---

## 九、已知问题

1. **CPU PWM 调压不可用**：原厂 DCMG150 DTB 中 `regulator@cpu (vcc0v8_a53)` 为 `status="disabled"`，该板不使用 PWM 调压、CPU 固定 1 GHz 正常启动。而 ZWRT 继承的 PWM 引脚（`p0-13`、`p0-8`、`p0-9`）与 dual-BoB 光路物理复用：
   - `p0-13 (gpio0.14)` → GPON 光路 2:1 SerDes MUX（`gpon-mux-gpios`）
   - `p0-8  (gpio0.9)`  → GPON BOSA I2C1 SCL
   - `p0-9  (gpio0.10)` → GPON BOSA I2C1 SDA

   若 PWM 驱动占用这些引脚，strict pinmux 会拒绝 PON 的 MUX/I2C GPIO 请求（`-EINVAL`，曾导致"驱动未就绪"、`/dev/zte-pon` 不存在）。因此本 DTS 直接 `&pwm { status = "disabled"; }`，与已验证的原厂 combo-PON 板 G7715V5 一致。**影响**：CPU 无 DVFS/动态调压，固定在 1 GHz（功能正常、无性能问题），`pwm` 相关 sysfs 节点不可用。这是保留 GPON 光路的必要取舍。

2. **面板灯与按键**。DCMG150 V1 样机逐灯测试确认电源、注册、上网、电话、无线、USB、LAN2 至 LAN4 和下行共十盏灯可由独立 GPIO 控制。GPIO1.7 仍用于 GPON 发射使能。灯位验证只确认控制关系，实际业务状态请另查接口或光口统计。

   红色光信号灯对应的 GPIO2.2 在当前 DTS 中用于上行发射控制，暂不分配给 LED。LAN1 插线后会亮，但未观察到它跟随 GPIO4.2 的亮度写入变化，控制方式待确认。

   WLAN 键使用 GPIO2.3 和 KEY_WLAN。短按 WLAN、RESET 均已在隔离默认动作的内存版中观察到按下和释放事件。默认动作及长按行为尚未验证。
