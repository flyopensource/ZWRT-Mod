# ZWRT-Mod

ZWRT-Mod 是上游 [fxfall/ZWRT](https://github.com/fxfall/ZWRT) `next` 分支的增强分支，重点在 **FTTR 主从组网**（ZWRT 自己做迷你 OLT 主光猫和从光猫）、**Mesh**、**NPU / Wi-Fi 硬件转发**和几台机型的移植。固件在本仓库 [Releases](https://github.com/vhu231/ZWRT-Mod/releases) 发布，再同步到各机型仓库。

- **上游原说明**：[README.origin.md](README.origin.md)。编译方法、支持机型、通用功能、PPU 槽位和调试接口都看那里。该文件是上游 `dcf957a0c4` 的 README 原文，最新版请看[上游仓库](https://github.com/fxfall/ZWRT#readme)。
- **当前上游基线**：已合入上游 `next` 的 `dcf957a0c4`（内核 7.3.10，含用 zmesh 替换 zte-meshd、LuCI 与 Mesh 安全加固等）。Mesh 现在是上游 zmesh（`zmeshd` / `zmesh-agent` / `luci-app-zmesh`），我们的 Mesh 与 FTTR 入网功能改为在它之上的附加改动。
- **本代码对应的是预发布版**，哪些项目实机测过以 Release 说明的验证表为准；已知风险和未验证项见[本预发布版的已知风险](#本预发布版的已知风险)。下表“最新 Release”一栏里的正式版仍是基于 `e8e63f4f56` 和 zte-meshd 的旧实现。
- 本页只写 ZWRT-Mod 在上游之上的改动。以前写在 README 里的细节（组播来源对照表、4-Bulk DDR 与 FAST_STAT、FTTR 伴随口 lan1 的队列、PPU 槽位分配等）见[旧版 README](https://github.com/vhu231/ZWRT-Mod/blob/86eb748cca/README.md) 和 [`docs/`](docs)。

## 支持机型与固件

| 机型 | 固件 | 用途 | 机型仓库（刷机工具、教程） | 最新 Release |
| :--- | :--- | :--- | :--- | :--- |
| 中兴 G7615AV5（移动版 `vid=104`） | Full / Lite | Full：FTTR 主光猫 + Mesh 控制器；Lite：FTTR 从光猫，零配置入网 | [ZWRT-G7615AV5](https://github.com/vhu231/ZWRT-G7615AV5) | [`v2026.12.21-86eb748cca`](https://github.com/vhu231/ZWRT-Mod/releases/tag/v2026.12.21-86eb748cca)（正式版，已实机验收） |
| 中兴 G100P / G100S-17N3（512 MiB 闪存） | Full / Lite | 同上 | [ZWRT-G100P-17N3](https://github.com/vhu231/ZWRT-G100P-17N3) | [`v2026.12.21-86eb748cca-g100p`](https://github.com/vhu231/ZWRT-Mod/releases/tag/v2026.12.21-86eb748cca-g100p)（正式版：Full 已在 G100P 上实机验收；Lite 和 G100S 未实机验证） |
| 中兴 F7005MV3（移动版 `vid=5`，无 Wi-Fi） | Full | 普通光猫 / 路由（无 Wi-Fi，不装 Mesh） | [ZWRT-F7005MV3](https://github.com/vhu231/ZWRT-F7005MV3) | [`v2026.12.18-116744a71e`](https://github.com/vhu231/ZWRT-Mod/releases/tag/v2026.12.18-116744a71e)（基于较旧的上游 `ba90ad2c4f`）；**本预发布版已包含 F7005MV3**（新上游与本轮改动），未在运营商 OLT 下实机验收前不覆盖机型仓库的固件 |

- **Full 与 Lite** 的区别在机型仓库的首次开机默认设置：Full 打开 FTTR 口的迷你 OLT，并默认作为 Mesh 控制器；Lite 默认作为有线回程的 Mesh agent，插光纤自动入网；接普通 LAN 口（网线回程）时，从本预发布版起需要先在主光猫上打开配对窗口（见下文 Mesh 一节）。软件包上 Lite 只是 ZWRT 默认软件集加少量工具，不含存储、共享、VPN 等应用。
- G7615AV5 的发布固件不含 `cpufreq` / `luci-app-cpufreq`；各版本实际包含的软件包以 Release 附带的 `.manifest` 为准。
- 本仓库 Releases 只放固件。G7615AV5 和 F7005MV3 的机型仓库 Release 另附刷机工具（BootWeb / bootweb 救砖镜像、过渡 initramfs、开 Telnet 工具）；G100P 机型仓库的最新 Release 只有固件，zttl 套件见下文。

### 上游新增的机型

下面几台机型的支持来自上游，代码已随 `dcf957a0c4` 合入。**ZWRT-Mod 不发布它们的固件，也没有测试过**，状态以 [README.origin.md](README.origin.md) 和上游仓库为准。

| 机型 | 平台 | 说明 |
| :--- | :--- | :--- |
| CMDC HX5-FM1Pro（移动版 `vid=155`） | ZX279132 | 上游 #350 |
| 中兴 ZXHN Z500 | ZX279128 | 上游 #401，部分可用 |
| 中兴 F4610U / F7610U / F7610M0 | ZX279131 | 上游 #346；只有从内存启动的 initramfs，原厂闪存只读；上游 README 的机型表没有列出 |

### 标签与文件

- 标签格式 `vYYYY.MM.DD-<10 位提交哈希>`，哈希是构建所用的本仓库提交。同一份代码的 G100P 固件在本仓库用 `-g100p` 后缀，F7005MV3 预发布用 `-f7005mv3` 后缀（机型仓库里都不带后缀）。
- **预发布（Pre-release）= 没有完成实机验收**。每个版本的说明里逐项写明哪些实机测过、哪些没有。

| 文件 | 用途 |
| :--- | :--- |
| `zwrt-<机型>-full-squashfs-sysupgrade-<tag>.bin`、`zwrt-<机型>-lite-squashfs-sysupgrade-<tag>.bin` | 已经是 ZWRT 的机器在 LuCI「备份与升级」或 `sysupgrade` 刷写；原厂系统不能直接刷，先看下面的免拆刷机 |
| `zwrt-<机型>-full-<tag>.manifest`、`zwrt-<机型>-lite-<tag>.manifest` | 软件包清单 |
| `SHA256SUMS.txt` | 全部文件的 SHA-256 |
| `zwrt-<机型>-transit-initramfs-<tag>.itb` | 从原厂迁移用的内存过渡镜像，只从内存启动，不能在 LuCI 刷写 |
| `zwrt-g100p-zttl-<tag>.tar.gz` | G100P 免拆刷机套件 zttl（电脑端工具、原厂侧脚本、`zwrt-nandblk`、过渡镜像、Full 固件） |

`.itb` 和 zttl 套件只随预发布提供，**G100P 的这两种文件都未实机验证**；不是每个版本都带，以 Release 的文件列表为准。F7005MV3 的 `v2026.12.18` 文件名不带标签（`zwrt-f7005mv3-full-squashfs-sysupgrade.bin`）。

用 GitHub Actions 手动编译全部机型的固件包（选机型、下载产物）：见 [`docs/build-and-packages/github-actions.md`](docs/build-and-packages/github-actions.md)。编出来的包没有实机验证。

**有从光猫时，先升级全部 Lite 从光猫，再升级主光猫。** 主光猫先升级时，旧 Lite 的 5G Wi-Fi 会被改成 2.4G 的名称，直到它自己也升级。

升级前看对应 Release 的提示：例如 `v2026.12.19-0f16238734` 及更早的 G7615AV5 Lite、`v2026.12.19-047f5394c7` 及更早的 G100P Lite 升级到新版时必须不保留配置（`sysupgrade -n`）。

## 免拆刷机入口

| 机型 | 入口 | 说明 |
| :--- | :--- | :--- |
| G7615AV5 | [一键免拆部署教程](https://github.com/vhu231/ZWRT-G7615AV5#二一键免拆部署教程支持多台批量刷机) | Windows 上运行 `一键刷机_G7615AV5.bat`：自动开 Telnet、全分区备份、装 BootWeb 恢复台、刷 Full 固件并自检；也可以先装 BootWeb 再在网页里手动选包（[方式 B](https://github.com/vhu231/ZWRT-G7615AV5#方式-b先刷入-bootweb-网页恢复台再在浏览器手动选包刷机)） |
| G7615AV5 | [BootWeb 日常救砖与还原原厂](https://github.com/vhu231/ZWRT-G7615AV5#三zte-bootweb-日常救砖双系统切回原厂与卸载还原) | 按键或命令进入网页恢复台，引导回原厂系统，或用备份彻底还原 |
| G7615AV5 | [常见问题与进阶用法](https://github.com/vhu231/ZWRT-G7615AV5#六常见问题与进阶用法) | 不装 BootWeb 时可用旧的两阶段过渡 initramfs 直刷（一键刷机菜单选 `3`） |
| G7615AV5 | [FTTR 主从组网](https://github.com/vhu231/ZWRT-G7615AV5#四fttr-主从组网) | 接线、光衰要求、从光猫各状态下的行为 |
| G100P-17N3 | [安装](https://github.com/vhu231/ZWRT-G100P-17N3#五安装) | 先用 `/proc/mtd` 判断现有分区布局；从 Heroicus 464 MiB 固件刷入已实测 |
| G100P-17N3 | [方式 A：免拆套件 zttl](https://github.com/vhu231/ZWRT-G100P-17N3#方式-a本仓库的免拆套件-zttl) | 原厂系统 → ZWRT，以及用完整备份刷回原厂。**套件和过渡镜像都未实机验证**，迁移过程有断电即无法开机的窗口，第一次使用请全程接 TTL 串口并保存完整原厂备份 |
| G100P-17N3 | [方式 B：Heroicus 手工流程](https://github.com/vhu231/ZWRT-G100P-17N3#方式-bheroicus-v123-的手工流程参考) | 参考用，同样需要 TTL |
| F7005MV3 | [一键免拆部署教程](https://github.com/vhu231/ZWRT-F7005MV3#二一键免拆部署教程支持多台批量连续刷机) | 运行 `一键刷机_F7005MV3.bat`：备份、写 bootweb 救砖、两阶段刷入并自检；救砖见[第三节](https://github.com/vhu231/ZWRT-F7005MV3#三bootweb-网页救砖与常见问题) |

## 在上游基础上做了什么

标注说明：**默认开 / 默认关**指固件出厂设置；“已实机验证”只指 Release 说明里写明测过的项目；没写这几个字的条目不代表测过，以对应 Release 的验证表为准。

### FTTR 迷你 OLT（主光猫，`zte-fttrd`）

- **ZX201 接收寄存器对齐原厂**（`urx_profile=stock`，按设备树自动选择）：修复多从光猫时的重锁死锁。G7615AV5、G100P。已实机验证（两组台架，从光猫 `OMCI_SYNCED`、relock 0）。
- **硬件 SR-DBA**（`zte_fttr.global.dba_mode=hw`，默认开，照原厂）：ZX201 按从光猫上报分配上行带宽；启动失败或无从光猫能发上行时自动退回静态平分。说明见 [`docs/experimental-hooks.md`](docs/experimental-hooks.md)。
- **上行突发漂移跟随**（`drift_control`，默认开，可设 `0` / `1` / `monitor`）：按原厂方式跟随所有从光猫的漂移。
- **2.488G 对称 GPON 从光猫发现**（`gpon_sym`，按设备树自动）：中兴原厂对称 GPON 从光猫的接入未实测。
- **乱码 PLOAM 时重启激光**：每个 SN 应答都解不出时重开激光，针对 `v2026.12.19` 版的已知问题“从光猫偶发迟迟不上线”。
- **普通 GPON ONU 作从光猫（[fxfall/ZWRT#323](https://github.com/fxfall/ZWRT/issues/323)）**：诊断信息和兼容选项（如 `keepalive_by_burst`）。
- **管理 VLAN**（默认开，VID 4000）：主光猫经 OMCI 给 ZWRT 从光猫建管理通道，有独立子网、DHCP 和防火墙区；从光猫只对受信任的主光猫放行 TCP 22 / 80 / 443，请给从光猫设置 root 密码。LuCI 列出每台从光猫的地址；原厂从光猫不下发。
- **UX3326S BoB**（G100P 的 FTTR 光模块）驱动。G100P 上的激光关断保护（`kill -9 zte-fttrd` 后内核立即关光）已实机验证。
- **LOID 认证**（主光猫侧，可选，默认不启用）：ZWRT 从光猫打开 `pon.main.fttr_slave` 后才会上报 FTTR 的 LOID，自动入网时会自动打开。LOID 密码不在日志、ubus 状态和 LuCI 里显示，页面留空表示保留原值。**未实机验证**。
- **YHTC 从光猫光功率修正**（`zte_fttr.global.onu_optical_fix`，默认开）：部分 YHTC GPON ONU 在 OMCI 里按 dBuW 上报收发光功率（比实际高 30 dB），只对已知厂商、且数值在 dBm 下不可能时减 30 dB，其他 ONU 不改；LuCI 标出修正过的值，悬停显示原始值。**未实机验证**。

### FTTR 主光猫的硬件转发

- **光口上行 NPU 硬件卸载**（`hw_upstream`，默认开）：从光猫上来的二层 / NAT 流量和组播在 NPU 里转发；开启后短时间内连续异常重启会自动暂停为 `held`，稳定后重试。
- **`fttr0` 撤防与二层老化**：`fttr0` 停用或关闭 FTTR 时立即撤掉硬件上行、清空 FDB 和 ZCAM；纯二层流量每 30 秒刷新或老化。代码已合入，**没有专项实机日志**。
- **FTTR 数据通路（补丁 755）**：同口回环、隔离、载波失效清表、OMCI 与优先级队列、FTTR FDB 1024 条。
- **多从光猫广播回声过滤**：主光猫按源 MAC 找回来源 GEM、只复制给其他从光猫，从光猫丢弃自己广播的回声（debugfs `pon_echo_drops`）。已实机验证（两台从光猫在线，报错 0 次）。

### 从光猫入网

- **零配置入网**（事件驱动）：现在由上游 `zmesh-agent` 的 FTTR 纳管状态机完成：`zte-pond` 收到 ZWRT 主光猫身份后由热插拔通知 `zmesh-agent`，把 `pon` 加入 `br-lan`、开无标签 GPON 硬件转发、关本机 DHCP，并加入 Mesh 同步 Wi-Fi。旧版（zte-meshd）在 G7615AV5 上恢复出厂后零接触入网已实机验证；**zmesh-agent 实现未实机验证**。
- **从光猫纳管加固**（我们在 zmesh-agent 上的附加改动）：只在 OLT 认证通过（`AUTH_STATUS=1`）后自动入网；OLT 下发的字符串过滤后再用；级联时强制 `br-lan` 开 STP。**未实机验证**。
- **解绑**：LuCI 或 `zmesh-agent --fttr-unbind` 恢复纳管前的配置、把 `pon` 移出 `br-lan`、恢复独立路由地址和 DHCP，Wi-Fi 改用默认名称（加密和密钥不变），并写 `user_disabled=1` 停止自动重新纳管。纳管会把从光猫的 `zmesh.global.enabled` 写成 0，所以 LuCI 本机解绑不要求先启用 Mesh；解绑后只有恢复出的配置里 Mesh 是启用的，才会重新启动 `zmeshd`。只有在这台机器上的两种明确操作会清除该标记：在 LuCI 快速设置里把 Mesh 从关闭改为启用并保存（Mesh 本来就开着时保存不算），或在 LuCI 总览页解绑后显示的提示里点“恢复自动接入”（确认后清除标记并通知 `zmesh-agent` 立即重新评估）。WPS 键和 LuCI 配对按钮都不会清除。清除后机器只是重新具备被纳管的资格，`zmesh-agent` 的其他条件（OLT 认证、本机不是已配置密码的 Mesh 控制器等）仍然适用。**未实机验证**。
- **级联中继**默认关（`fttr_cascade=0`，1:N 星型），可在 LuCI 快速设置里打开。
- **原厂中兴从光猫**：RoomPON 主端在 `zmeshd` 的 `zte_oem` 模块里（设置在 `zmesh.roompon`，Mesh 关闭时 `zmeshd` 只为它运行；页面在「Mesh 网络 → 原厂从光猫」），原厂从光猫可在 ZWRT 主光猫下注册，主光猫可查看状态、客户端、无线信息并重启 / 升级它；旧的 `zte_roompon` 设置升级时自动迁移。旧版的 `zte-roompon` 和 `luci-app-zte-roompon` 两个包已删除。原厂从光猫默认不会发起 ACD 厂商查询，设 `zmesh.global.zte_acd=1` 后才会（未实机验证）。旧版（zte-meshd）下原厂 G1615 的零接触入网、Mesh 同步和状态上报已实测；zmesh 下的情况见[已知风险](#本预发布版的已知风险)。

### Mesh（上游 zmesh + 我们的附加改动）

- **按频段下发 Wi-Fi**：2.4G 和 5G 用不同名称、密钥时，从光猫也按频段拿到各自的配置；打开双频合一时统一成一个名称。
- **入网门控**：上游的“配对窗口门控”（`wps_gate_1905`，默认开）现在真正生效：`zmeshd` 只给配对窗口打开期间、或已登记的 agent 回 WSC M2。FTTR 主光猫上从 `fttr0` 学到的 agent（光纤从光猫及其下挂设备）自动登记，不需要配对；登记表存在 `/etc/zmesh/enrolled`，升级保留。
- **Lite 接在普通 LAN 口**（网线回程，不走光纤）时，**需要先在主光猫上打开配对窗口**（LuCI 或 WPS 键）才能入网；这是保留上游门控的结果，与旧版 zte-meshd 的“插网线即入网”不同。
- **默认角色（Full / Lite）**：Full 默认 Mesh 控制器，Lite 默认零接触 agent；只用有线回程（光纤或网线），默认不开双频合一和级联。由 `CONFIG_ZMESH_EDITION` 或机型叠加层设置，每个版型只执行一次，尊重 `user_disabled`。从旧版 zte-meshd 升级时角色和配置自动迁移。
- **原厂式 Wi-Fi 接管**：保留用户自己的 AP，只追加 Mesh 选项并记录原值，关闭 Mesh 时还原；只用 uci 打开 Mesh 时也会接管。把用户原来的 Wi-Fi 名称和密码导入 Mesh 配置（启用 Mesh 不改 SSID）只在以下情况发生：Full 版型首次设置（`91-zmesh-edition`），或从 zte-meshd 迁移时旧配置里没有 Wi-Fi 的已启用控制器（`90-zmesh-migrate`）；这两处写 `import_local_wifi=1`，之后 zmeshd 以控制器角色启动、且 Mesh 配置仍是默认（SSID `ZMesh`、无密码、未配置）时才导入一次。Lite、包默认配置和 LuCI 快速设置都不导入，LuCI 用表单里填的 Wi-Fi。
- **WOE 开关**：LuCI 高级设置里的 Wi-Fi 硬件转发开关现在真正生效（写入 mt76 模块参数，重启后生效）。
- 以上附加改动正在拆成 PR 提交上游（见[向上游提交](#向上游提交)）。**全部未实机验证**。

### Wi-Fi 硬件转发（WOE）

- **MT7915 / MT7916**：硬件 BA 重排自愈、按原厂的 token 划分和 CPU 环、TX_FREE 丢包计数。G7615AV5。
- **MT7993（G100P）**：ZX279133 的 MT7993 WOE 适配（PPU Variant C）、原厂 TCF 队列模式（按设备树启用）、5G Band 1 Ring 9 RRO 回填。
- **SER 复位与持久化 RX slab**：修复重载 `mt7996e` / `mt7915e` 后缓冲池槽位漂移、RX slab 重复和 TCF 误超时。G100P 上带流重载 5 次已实机验证。
- **双核亲和**：`zx279133-idm-local` 固定在 CPU0，Wi-Fi 中断按 `wifi-affinity.sh` 分配。G7615AV5 从光猫转发吞吐已实机验证（数字见 Release 说明）。

### 有线与 NPU

- **无标签 GPON L2 桥自动发现**（`l2br_gpon_untagged_auto`，默认开）；网桥需要第 7 个无标签入口端口时的槽位溢出处理；L2 FDB 缓存 LRU 淘汰。
- **有线同口路由回环**（`fnoffload.lan_hairpin`，默认开）：NAT loopback、单口多子网 / 多 VLAN 进硬件。**自研，偏离原厂**。
- **从光猫 光纤 → Wi-Fi 下行走硬件**（`npu.wifi_d21_pon_untagged_punt`，默认 `N`）：设为 `Y` 退回 CPU 路径。客户端扫描时的丢包问题见[已知风险](#本预发布版的已知风险)。
- **带标签 LAN/PON 转无标签 Wi-Fi（D-21 tagged）**（`npu.wifi_d21_tagged`，默认开，照原厂）。
- **4-Bulk DDR 流表、伴随口按速率限速、NPU 计数**（补丁 746）：4-Bulk DDR 是第一次真正生效，**未上机验证**。

### 组播 NPU 卸载

- **Wi-Fi 站点进组、无 querier 不装硬件组、FTTR 组播 GEM `0x0fff`**（补丁 750，包 `zte-mcast-offload`：有 PON 口的网桥默认开 IGMP/MLD snooping）。**未做专项实机验证**。
- 路由组播默认留在 CPU；补丁 751 的硬件路径默认关（`npu.mcast_route_hw=0`），未实机验证。

### 隧道

- 内核隧道网卡（6in4、6rd、IPIP、GRE、WireGuard 等）作为 flowtable 纯软件成员走软件快转（默认开，上游实现）；ZeroTier、Tailscale 等用户态 TUN 网卡不加入。说明见 [`docs/tunnel-and-cpu-paths.md`](docs/tunnel-and-cpu-paths.md)。
- 6in4 / 6rd NPU 路径（补丁 762/763）默认关，未实机验证。

### 默认关闭的实验性接口

路由组播硬件复制（751）、6in4 硬件转发（762/763）、USB WAN 直出（771）、隔离 Wi-Fi VAP 留在硬件桥（783）、WOE 省电站点上送 Q11（793）：只编译进固件，默认不启用，未实机验证。清单、开关和槽位见 [`docs/experimental-hooks.md`](docs/experimental-hooks.md)。

### G100P / G100S-17N3

- 上游已合入板级支持（设备树、`zte-wlan-caldata` 提取 MT7993 校准数据、`u-boot-env` 只读），但没有出镜像。ZWRT-Mod 出 Full / Lite 镜像，并补上 FTTR 主光猫（UX3326S、ZX279201 板级 GPIO）、MT7993 WOE 和 Lite 的级联 OLT 模式。
- **引导环境只读**：运行中的固件不写 `bootcmd`，只在迁移时写一次，没有双槽自动回滚。
- **迁移套件**（`zte-g100-migrate`）：过渡 initramfs、安装 / 恢复脚本和严格白名单的写闪存助手 `zwrt-nandblk`。**未实机验证**。

### G7615AV5 的 CPU 频率

频率表与原厂一致：没有 1400 MHz；1100–1300 MHz 需要先打开 boost。发布固件不含 `cpufreq` 包，默认不受影响。

### 已合入上游的改动

以下改动由上游维护者拆分、重写后合入 `fxfall/ZWRT`，这里不再算作独有：同一 PON 口下的 ONU 列表（`zte-ponctl peers`）、从 OLT 自动校时、BIP 持续重锁与激光租约、无标签 GPON L2 桥、双 BoB GPON 的 APD 懒探测、组播复制到 FTTR 口和伴随 LAN 口、伴随口上行按 RJ45 速率限速、漫游时保持 Wi-Fi 卸载、FTTR / Mesh 节点合并、MT7915 冷启动 EEPROM 超时修复、G100P 板级支持与 MT7993 校准数据。

## 本预发布版的已知风险

本预发布版基于上游 `dcf957a0c4`，Mesh 从 zte-meshd 换成了上游 zmesh。实机测过的项目以 Release 说明的验证表为准，没有列出的都没有测过。

- **从光猫下行走硬件**：客户端扫描 Wi-Fi 时，UDP 丢包比走 CPU 多。本版按原厂加了一项固件设置作为候选修复，还没有证实有效。
- **Wi-Fi 固件内部复位（SER）与整机重置**：复位后硬件转发卡住、G100P 整机重置后能连上但没有数据的问题已修复。都只用手动触发的复位验证过；G7615AV5 上自动检测到卡住时只会触发一次复位，没有恢复的话需要重启。
- **原厂中兴从光猫（如 G1615）**：按频段的 Wi-Fi 名称和密钥在内部构建上测过正确；并入 `zmeshd` 后的 RoomPON 管理功能和 ACD 查询没有实机验证。
- **三频从光猫**：2.4G / 5G / 6G 三组名称都不同时，6G 会拿到 5G 的配置。
- **Lite 接普通 LAN 口需要主光猫的配对窗口**（见上文 Mesh 一节），与旧版行为不同。
- **激光保护**：`zte-fttrd` 一小时内崩溃超过 5 次时不会再被拉起，激光保持关闭，需要手动重启服务或主光猫。
- **F7005MV3** 没有在运营商 OLT 下验收；G100P 的 Lite 版、G100S、过渡镜像和 zttl 套件没有实机运行过。
- 内核补丁 797 系列（隔离 SSID、FTTR、组播等加固）只做了编译检查。

需要稳定版本请继续用表格里的正式版。

## 向上游提交

我们的改动会拆成按主题的 PR 提给 fxfall/ZWRT，进度见 [我们提交的 PR](https://github.com/fxfall/ZWRT/pulls?q=author%3Avhu231)。

## 许可证

沿用上游：GPL-2.0，见 [COPYING](COPYING) 与 [LICENSES](LICENSES)。
