<img src="https://avatars.githubusercontent.com/u/53193414?s=200&v=4" alt="ImmortalWrt logo" width="140" height="140" align="right">

# ZWRT — ImmortalWrt for ZTE ZX279133 / ZX279132

> [!NOTE]
> **这里是 ZWRT-Mod**：基于上游 [fxfall/ZWRT](https://github.com/fxfall/ZWRT) `next` 分支（当前同步至 `0ef0edd7d4`，已含 `kmod-tun` 恢复、`kmod-tcp-bbr`/防火墙 `tcpcca` 开关与已回馈合入的 `#308`/`#315`/`#317` 加固版）的增强修改版。本节以下为上游原文。
>
> ### ZWRT-Mod 与上游 `fxfall/ZWRT` 核心区别对比
>
> | 领域 | 上游 `fxfall/ZWRT` (`next@0ef0edd7d4`) | 本仓库 `ZWRT-Mod` | 上游 PR 状态 |
> | :--- | :--- | :--- | :--- |
> | **FTTR 主光猫 mini-OLT** | 已有 `zte-fttrd` 完整测距/OMCI 基础，但缺持续 BIP 误码自动重锁 | 持续 `URX_BIP_ERR` 误码监控与异常测距相位自动 `zx201_relock()` 重锁（`zte-fttrd r16`），已通过 3 台 G7615AV5 两跳菊花链实测 | [#304](https://github.com/fxfall/ZWRT/pull/304) 已合入核心；BIP 自动重锁待提 PR |
> | **FTTR / 有线从节点零配置接入** | 已合入有线 `l2_onboard_req` 与节点合并，但尚无自动桥接 `pon` 的从光猫接入方案 | `zte-fttr-slave`（`zte-pon-tools r24`）自动识别主光猫并桥接 `pon` 至 `br-lan`、关本机 DHCP、改 DHCP 客户端、STP 优先光纤；`zte-meshd` 保留 `network.lan.fttr_slave=1` 无损免中断绑定快路径，配合 Lite 固件实现插光纤/插网线免按键自动入 Mesh（默认 `backhaul_mode=wired`、`smart_connect=0`）；改接运营商 OLT 自动还原 | [#317](https://github.com/fxfall/ZWRT/pull/317) 已合入（`977721b313`/`1ae14c6229`）；[#309](https://github.com/fxfall/ZWRT/pull/309) 由 Mod 独立维护 |
> | **NPU 硬件转发（FTTR 主/从 + 2.5G + 漫游）** | 已合入 2.5G companion 上行限速加固版（`d61c1b5ac0`）；FTTR 主从硬件转发与部分边界保护尚未合入 | ① 从光猫无标签 GPON 硬件直转（`l2br_gpon_untagged`，下行 1450–1590 Mbit/s，CPU 空闲 90%+）；② 主光猫光口上行二层/NAT 与组播硬件复制（`hw_upstream`，CPU 软中断 <1%，含重启保护：开启后 3 分钟内异常重启连续 2 次才暂停为 `held`，开机稳定 10 分钟后自动重试，连续 4 次失败后需重新保存配置）；③ 补丁 737/739 加固（`pon` 网桥 STP/`BR_ISOLATED` 校验、单终端漫游免全局 `topology_reset()`、`PPU_CORE_AGCLK` 恢复门控、`fttr_up_hw_sync` 锁保护、MISS Q4 标记、RJ45 Q4 避让与动态端口、活跃流保活与 FDB 老化） | [#308](https://github.com/fxfall/ZWRT/pull/308) 已合入（`d61c1b5ac0`）；NPU 边界加固待提 PR，FTTR 硬件转发在 Mod |
> | **Mesh 漫游与节点合并** | 已合入节点合并（`1ae14c6229`）与 Agent 免密保存（`543fbf3906`） | 在上游加固版基础上额外保留 `nl80211` 关联时长防陈旧漫游声明冲刷（`2s` 窗口）、FTTR 从光猫无损绑定快路径，以及默认关闭双频合一与无线回程 | [#306](https://github.com/fxfall/ZWRT/pull/306)、[#315](https://github.com/fxfall/ZWRT/pull/315)、[#317](https://github.com/fxfall/ZWRT/pull/317) 均已合入上游 |
> | **双 BoB GPON APD 懒探测（G7615AV5）** | `gpio2.4` APD 升压极性懒探测仅覆盖 XG-PON/XGS-PON 模式 | 补丁 `743` 将 `gpio2.4` 懒探测安全扩展到 GPON 模式（对 `GN25L95` 单字节 I2C 读 `0x51:0x68/0x69/0x6e` 判暗），兼顾 AC1T 零干扰与 V2.0/AC2T 高电平有效批次 | 待实测并提 PR（对应 [ZWRT-G7615AV5#4](https://github.com/vhu231/ZWRT-G7615AV5/issues/4)） |
> | **G7615AV5 Full 冷启 Wi-Fi 60s EEPROM 超时** | 大体量 Full 固件首次/冷启时 `mt7915e` 在 `preinit` 后与 `autosamba`/`automount` 竞争可能触发 60s EEPROM 固件加载超时 | `zte-wlan-caldata r3` 提前至 `/lib/preinit/86_zte_wlan_caldata` 准备校准（冷启约 18–21s 直接加载零超时），移除 `autosamba` 死等 30s 并过滤 `automount` 非块设备 | 待提 PR（对应 [ZWRT-G7615AV5#10](https://github.com/vhu231/ZWRT-G7615AV5/issues/10)） |
> | **PON / LuCI 实用增强** | `lan_pool` 过滤已合入（`977721b313`）；缺同口 ONU 统计、OLT 校时与 FTTR 硬件状态栏 | 被动监听记录同一 PON 口 ONU 列表（`zte-ponctl peers`）、OLT 自动校时（`olt_time`）、`luci-app-zte-pon` 从光猫状态卡与全量 EPON 中文翻译、`luci-app-zte-fttr` 硬件转发/误码重锁/`held` 告警 | Mod 专属增强 |
> | **预编译固件与发布规范** | 需自行编译 | 同步发布带版本号与 commit 前缀的 G7615AV5 Full / Lite（已移除高危 `cpufreq`/`luci-app-cpufreq` 防改频变砖）及 F7005MV3 预编译固件（[Releases](https://github.com/vhu231/ZWRT-Mod/releases)） | — |
>
> **预编译固件**：见 [Releases](https://github.com/vhu231/ZWRT-Mod/releases)，包含 F7005MV3 与 G7615AV5（Full 主光猫 / Lite 从光猫，支持即插即用光路接入、多级菊花链与自动加入 Mesh）。
>
> **刷机工具、详细接线与实测报告**：[ZWRT-G7615AV5](https://github.com/vhu231/ZWRT-G7615AV5)、[ZWRT-F7005MV3](https://github.com/vhu231/ZWRT-F7005MV3)。

基于 [ImmortalWrt](https://github.com/immortalwrt/immortalwrt) `openwrt-25.12` 与 **Linux 7.3.9** 内核，面向中兴 **ZX279133 / ZX279132 (ARM64 Cortex-A53)** 路由与光猫家族的开源统一适配项目。

所有机型均遵循标准 ImmortalWrt 目录与构建规范，无需额外脚本或自定义 `defconfig`，直接通过 `make menuconfig` 选择机型即可编译产出可刷写固件。

> [!IMPORTANT]
> **主线架构说明（ZWRT v4.0 — `ZFP V4.0` 三层全栈硬件加速与双 SoC 微码平权基线）**
> - 当前 **`next`** 分支已正式升级为 **ZWRT v4.0（`ZFP V4.0`）** 架构（`master` 保留旧版基线）：在四分区 `ZFP` 基本块微码闭环、7 包独立原生 ELF 解耦用户态与去品牌化通用驱动基线上，全面落地 **`nf_flow_table → fnoffload → npu` 三层无锁/保序硬件加速体系** 与 **`ZX279133` / `ZX279132` 双 SoC 微码能力平权**。
> - **提交 Issue 必看**：请按本文下方 **[《测试接口、故障诊断与 Issue 提交规范》](#测试接口故障诊断与-issue-提交规范)** 先在实机运行 `zwrt-ppu-selftest --all` / `--all --json` 并附上对应模块调试输出。
> - **提交 PR 与二次开发必看**：向本仓库提交任何新机型适配、驱动修复或插件 PR 前，**请务必先完整阅读 [`docs/new-device-and-pr-guide.md`](docs/new-device-and-pr-guide.md)**；凡涉及 NPU/PPU 微码必须严格遵守指令槽 **「登记 → 注册 → 销毁」** 全生命周期闭环。
> - **默认关闭的实验性口子**：原厂没有对应硬件路径的自研功能（路由组播 `mcast_route_hw`、6in4 `zfp-6in4`、USB WAN 直出、D-21 isolated 等）只编译进固件、默认不启用、未实机验证，验收只检查"关闭 = 无影响"。完整清单、开关方法、槽位和已知限制见 [`docs/experimental-hooks.md`](docs/experimental-hooks.md)。
> - **本轮转为正式功能、默认开启**（都在统一验收里实测，未经实机验证前不算定论）：FTTR mini-OLT 硬件 DBA（`zte_fttr.global.dba_mode=hw`，照原厂，可自动或手动回退到静态平分）、带标签 LAN/PON 转 Wi-Fi D-21（`npu.wifi_d21_tagged=Y`，照原厂）、有线同口路由回环（`fnoffload.lan_hairpin=Y`，**自研，偏离原厂**）。说明和关闭方法见 [`docs/experimental-hooks.md` 的《已转为正式功能（本轮）》](docs/experimental-hooks.md#已转为正式功能本轮)。

---

## ZWRT v4.0 与 ZFP V4.0 核心架构特性

ZWRT v4.0（`ZFP V4.0`）围绕 L1 `nf_flow_table`、L2 `fnoffload.ko`、L3 `npu.ko` 及九大外围加速域完成了全链路正确性加固与多核无锁/保序性能升级：

1. **`ZFP V4.0` 四分区微码架构、双 SoC 平权与「登记 · 注册 · 销毁」100% 闭环**：全部 `zfp-*` / `ZFP_*` 硬件加速器按 **Zone G / Zone E1 / Zone E2A / Zone E2B + `2,444` 槽黄金冻结预留区** 紧凑排布；消除跨代异常计数器依赖，**解锁 `ZX279132`（四核 A53，如 `G7615`）在 `zfp-esp`、`zfp-tnl-rss`、`zfp-frag` 与 `zfp-tun` 上与 `ZX279133` 的微码能力平权**；严格执行前置台账**登记**、`static_assert` 与 `-ESTALE` 原子**注册**、以及包含 `zfp-tun`（`56` 槽）在内的未启用/运行期停用逆序摘钩排空并 `100%` 刷回 `IDLE`（`0x0018000000000040ULL`）**销毁**回收。
2. **L1 `nf_flow_table` 四分片保序卸载与零分配无锁快径**：将无序建拆流工作队列升级为 **4 分片方向对称五元组保序队列（`nf_ft_hw_0..3`）** + **`NF_FLOW_WANT_DEL` 拆流锁存状态机**（配合同轮反向流 `-EAGAIN` 即时二次提交，根除 WAN→LAN 首包 `1000ms` 卸载空窗与端口快速复用陈旧流残留）；引入 `nf_flow_clients` 锁外邻居解析与 RCU 无锁终端绑定、Per-CPU `nf_flow_rule` 零堆抖动暂存池、以及内联 `struct nf_conn` 填充区的**零 ABI 漂移无锁 SQM 标签**；完整支持 **`802.1ad + 802.1Q` 双层 QinQ**、VLAN `egress-qos-map` **`802.1p PCP` 软硬件无损透传**、`GREv0` 纯 L3 NAT 与叠加 `PPPoE + 4in6` 预封装 GSO 分片卸载。
3. **L2 `fnoffload.ko` 万兆光口 VLAN 翻译卸载与硬件表一致性屏障**：解锁 **10Gbps PON OMCI `VLAN Translation` 与 `Untagged → PUSH_ANI` 全硬件卸载**（`pon_wire_vid` / `pon_host_vid` 双域配对并支持无损原地 SQM QoS 重绑）；默认归一化 `4in6 / DS-Lite` 动态 IPv6 Flow Label 防 `16` 槽 `WANID` 耗尽；采用 `64B` 单缓存行 16 项半字节无分支 CRC-32 查表（`8x~16x` 提速 IPv6 流键与 `SDT14` DDR 溢出桶哈希）；落实 RCU 安全 `NETEVENT_NEIGH_UPDATE` 陈旧 `FAST_IKEY` 目的 MAC 精准淘汰、IPv6-PD `/64` 前缀级老化清理（保留 `fe80::/128`）、`SE-DDR` 先发布后挂 `IKEY` + 拆流 `2μs` 排空屏障，以及超 `8` 槽 `SPA_ONU_MAC` 的 WAN `macvlan` PPPoE 双栈对称软件回退。
4. **L3 `npu.ko`、`kmod-npu-tun`、BTTL SEC `Half-ZC` 与 0-CPU WOE 在线自愈**：
   - **TUN XDP 直通与路由微缓存**：`tun_xdp_xmit` 实现栈上零分配 8 路 L3/L4 流哈希记忆化同流归并、多队列对称分发与单次 `ptr_ring` 锁合并，配合 `zx279133-idm` Per-NAPI 无锁 `rt_genid_ipv6` 路由微缓存与 DSA VLAN 过滤网桥 `PVID` 隔离校验；
   - **BTTL SEC `64B` 安全 DMA 与批门铃回收**：所有写内存零拷贝入口强制 `64B` Cacheline 双端对齐（根除非一致性 ARM64 `DC CIVAC` 越界踩踏），新增原地加解密 `Half-ZC`（`ZX_BPOOL_DST_ONLY`，拷贝 `2 → 1` 且零 `kmalloc`）、单锁位图批量归还 PD0 弹跳槽与统计批聚合；
   - **O(1) 硬件表索引、低开销遥测与无线自愈**：`zx279133-host` 256 桶 `O(1)` MAC 哈希、`PLCR-4K` `O(1)` 共享限速桶哈希与 `7-bit cap_gen`（`128` 代）、仅按活跃端口单字读取 `SE-DDR` RED 队列深度（削减 `66.7%~85%` 间接寄存器轮询）、`ZX279201` `lan1`（SSCH Port 4）硬件整形与 `0x0703` 伴随帧硬件 `RXHASH` 保留、`wifi_wcid_valid` 位图加速与下行 WMM 优先级恢复，以及 `QCN9224`（`ath12k`）WOE 发送池故障 **SER 在线排空重武装自愈状态机**。
5. **`zte-core` 7 包域解耦、去品牌化驱动抽象与一站式自检**：保持 7 个独立原生 ELF/APK 软件包边界、通用 `zx279133-ge` 与 12 组声明式 PON SerDes HAL（`zx279133-pon-serdes.c`）、DebugFS 控制节点交互式 TTY 行缓冲分片幂等写入兼容，以及 `zwrt-ppu-selftest` 10 个测试域一键自检。
6. **FTTR / Mesh 通路预留、二层防环与发行版标识统一**：预留 FTTR `UNI56`（`zfp-mesh`）快转通路，隔离 802.11s `MESH_POINT` 与 WLTBL，豁免 4-addr WDS 回程客户端隔离，为 `zfp-l2b` 增加 STP `BR_STATE_FORWARDING` 防环守卫；默认系统标识、主机名与无线 SSID 统一为 `ZWRT 25.12-SNAPSHOT` 与 `ZWRT-2G` / `ZWRT-5G`。

---

## ZFP V4.0（ZWRT Fast-Path V4.0）硬件加速器介绍

`ZFP V4.0` 将 NPU PPU 指令 SRAM（`ZX279133` `12,288` 槽 / `ZX279132` `16,384` 槽）划分为原厂基线区（`Zone B: PC 0..5271`）、`< 8192` 黄金区与三大 `>= 8192` 开放扩展区，在不新增额外微码槽占用的前提下实现 **`ZX279133` / `ZX279132` 双 SoC 核心微码平权与动态模块 100% `IDLE` 擦除闭环**。所有加速模块统一以 `zfp-*` 命名，可在实机执行 `zwrt-ppu-selftest`（支持 `--toggle-test` 无损动态切换测试）核验加载状态：

- **Zone G（`PC 5272..8191`，2,920 槽）**：`< 8192` 13-bit 条件分支黄金核心区（已用 `5272..5747`；**`PC 5748..8191` 共 `2,444+` 槽黄金预留池严格冻结**，仅限 `<= 16` 槽 `13-bit CBR/BREG` 直接跳转极小桩申请）。
- **Zone E1（`PC 8192..10799`，2,608 槽）**：通用 `>= 8192` 扩展主池（已用 `8192..9063` 承载 RSS、ONU/PPPoE、OMCI 及 `ZX279132` 序言，另有 `9324..9355` 为 4-Bulk DDR Miss-Chain；**`PC 9064..9323` 与 `9356..10799` 共 `1,704` 槽开放申请**）。
- **Zone E2A（`PC 10800..11799`，1,000 槽）**：流控/无线/伴侣/隧道扩展池（已用 `10800..11335`，其中 `zfp-fttr` 下行占 `11316..11327`、上行 GEM CPU 尾占 `11328..11335`）。`PC 11336..11799` 本轮按 lane 固定分配（4 对齐）：`11336..11351` 保留（原计划给 kernel lane 746，746 没有占用任何槽）、**`11352..11383` 组播（`zfp-fttr-mcgem` 占 `11352..11359`，实验性 `zfp-mcast-route` 占 `11360..11383`，默认不装载但槽位保留）**、`11384..11447` fttr-olt-hw（755 已用 `11384..11403`：`zfp-fttr-l2hp` `11384..11391`、`zfp-fttr-hp` `11392..11403`；`11404..11447` 保留给 fttr-olt-hw）、`11448..11575` tunnel-hw（默认关闭的实验性 `zfp-6in4`：程序占 `11448..11539`，只在启用时写入；`11540..11575` 保留）、`11576..11607` wired-wan-hw、`11608..11671` av5-wifi-mesh（实验性 `zfp-l2b-wifi-iso`，783，默认关闭：程序占 `11608..11627`，只在启用时写入；`11628..11671` 保留）、`11672..11799` 预留；超出各自 lane 先找主会话。
  - 有线/WAN 分段 `11576..11607`（`ZFP_WIRED_WAN_START..END`，`static_assert` 守界）：`zfp-l2b-ut-ovf` 占 `11576..11579`，其余 `11580..11607` 留给本分段。
- **Zone E2B（`PC 11800..12207`，408 槽）**：代理/TUN/分片/加密扩展池（已用 `11800..11879`；**`PC 11880..12207` 共 `328` 槽开放申请**，`12208+` 为原厂静态尾表禁区）。

| ZFP 模块 | 所在区域 / PC 范围 | 核心功能说明 | 加载与硬件门控策略 |
| :--- | :--- | :--- | :--- |
| **`zfp-rss`** | Zone E1 (`8192..8907`) | 硬件接收流哈希分发（RX RSS），双核反对称队列隔离并协同 `zfp-tun` 分流队列 | `ZX279133` / `ZX279132` 全机型默认启用 |
| **`zfp-esp`** | Zone G (`5272..5303`) | IPsec ESP 硬件接收分流与 GRO 卸载（Sub1/Sub2 入口补设 `L3` 偏移基址并联动下游 `zfp-tnl-rss`），配合 BTTL SEC `64B` 安全零拷贝 / `Half-ZC` 硬件加解密 | `ZX279133` / `ZX279132` 全机型默认启用 |
| **`zfp-pppoe`** / **`zfp-onu`** | Zone G (`5304..5315`)<br>Zone E1 (`8908..8943`) | PPPoE 与直连 ONU 光口硬件封解包、OMCI VLAN 翻译卸载及 `8` 槽 `SPA_ONU_MAC` 准入协同 | 全机型 / 直连光猫按需启用 |
| **`zfp-omci`** | Zone E1 (`8944..8955`) | 原生光猫 OMCI 管理通道 IDM 硬件收发加速 | 仅 PON 机型启用；非 PON 机型 0 槽 IDLE |
| **4-Bulk DDR Miss-Chain** | Zone E1 (`9324..9355`)<br>`ZX279132`：`12788..12819` | SE-DDR 硬件流表 4 路（4-Bulk）查找：首路未命中时链式查其余各路，使 DDR 流表扩到 `ddr_ways=4` | PPU 准备阶段装载并逐字读回校验（dmesg `PPU 4-Bulk DDR Miss-Chain installed`） |
| **`zfp-l2b`** / **`zfp-l2b-epon`** / **`zfp-l2b-wifi`** | Zone G (`5356..5639`)<br>Zone E2A (`11100..11123`) | 纯二层透明桥、LAN↔LAN、EPON 裸桥及有线↔无线二层单播硬件快转，带 STP 转发态守卫；`zfp-l2b` 范围内的 `5622..5627` 是 `zfp-l2b-tpid`（带标签帧外层 TPID 不是 `0x8100` 就上送 CPU） | 按桥接模式动态加载；纯 L3 模式下自动擦除回 IDLE |
| **`zfp-tnl`** | Zone G (`5716..5723`)<br>Zone E2A (`11196..11199`) | 单通 / 双通 4in6、PPPoE+4in6（默认动态 Flow Label 归一化收敛 WANID）与 NAT66 的 ZCAM 硬件内联封装 | 全机型支持，默认启用 PPPoE+4in6 加速 |
| **`zfp-tnl-rss`** | Zone G (`5724..5747`)<br>Zone E2A (`11200..11315`) | 隧道封装流量（4in6 / 6in4 / GRE 等）按内层五元组对称哈希 RSS 分发 | `ZX279133` / `ZX279132` 全机型默认启用 |
| **`zfp-6in4`**（实验性，默认关闭） | Zone E2A (`11448..11539`，登记 `11448..11575`) | 6in4 / 6rd（sit）双向硬件转发的预留代码：原厂没有 6in4/IPIP 硬件卸载，本路径未经实机验证 | 默认关闭（`nf_flow_table.hw_6in4=0`、`fnoffload.tun_6in4_offload=0`）：不装载、不改 PPU，6in4 走软件快转；两个参数都置 1 才按需装载；`PC 2958` 同时接受原厂字和 4-Bulk DDR 链改写后的字，DDR 链装载时也能启用，见 [`docs/tunnel-and-cpu-paths.md`](docs/tunnel-and-cpu-paths.md#6in4-与-pc-2958)；PPPoE / 带 VLAN 的 WAN 不卸载 |
| **`zfp-sqm`** | Zone E2A (`10800..10807`) | NPU Smart SQM v5 硬件队列调度、`2,028` 桶 `PLCR-4K` `O(1)` 共享限速桶、DPI 与活跃端口单字 RED/USCH 遥测 | 支持无损动态开关（关闭即摘钩透传且与 `4in6` 零冲突） |
| **`zfp-acl`** | Zone E2A (`10808..10823`) | 本地转发 ACL 与客户端级硬件限速控制（联动 `zx279133-host` `O(1)` MAC 哈希表） | 随 `zte-client-limits` / NPU 策略联动 |
| **`zfp-wifi`** / **`zfp-wmm`** | Zone E2A (`10824..10875`) | 无线硬件快转、`wifi_wcid_valid` 位图加速、Fake-IP 旁路、每 VAP 隔离/回环及 VLAN PCP / DSCP→WMM 优先级恢复 | 通用无线快转常驻；WMM 仅带硬件 WOE 机型启用 |
| **`zfp-woe-mtk`** / **`zfp-woe-qca`** | Zone G (`5640..5715`)<br>Zone E2A (`10896..11099`) | 0-CPU WOE 无线硬件卸载互斥覆盖区：MT7916（`mt76`）与 QCN9224（`ath12k`，含 TX 池故障 SER 在线排空重武装自愈）独立适配 | 按无线芯片互斥加载；无 Wi-Fi 机型 0 槽 IDLE |
| **`zfp-x2g5`** | Zone G (`5324..5355`)<br>Zone E2A (`11124..11179`) | `ZX279201` 伴随桥 10GBASE-R `UNI57` 2.5G 网口硬件卸载（保留硬件四元组 `RXHASH` 并支持 SSCH Port 4 硬件整形） | 仅配备 `ZX279201` 伴随桥机型启用 |
| **`zfp-mesh`** | Zone E2A (`11180..11195`) | FTTR `UNI56` 及 802.11s / 4-addr WDS Mesh 回程与漫游硬件快转预留 | 伴随桥 / FTTR & Mesh 场景按需启用 |
| **`zfp-usb`** | Zone E2A (`11136..11163`) | USB 网卡 / 外设 NPU 硬件回环快转（独立 vport 47，为 USB WAN 保留 / SSCH Port 0） | 按设备树活跃 xHCI 节点动态门控加载；无空闲 SMAC0 机型的 vport 47 直出为**实验性接口、默认关闭**（原厂无 USB WAN、未实机验证；默认 `npu.usb_wan_egress=loop`，手动 `direct` 才启用；`loop`/`off` 下这类机型不写 `zfp-usb` 和 Disp1936 `PC 5317` 槽） |
| **`zfp-l2b-ut-ovf`** | Zone E2A (`11576..11579`) | `zfp-l2b` 第 7 个无标签入口端口（LAN 1..6 + FTTR `UNI56`）的 `in_port` CBR 与落空 JMP，由 Ext `PC 5492` 跳入 | 仅当网桥需要 7 个无标签 LAN 口时写入；否则 IDLE；非空闲则不覆盖并计 `ut_slots_full` |
| **`zfp-l2b-wifi-iso`**（实验性） | Zone E2A (`11608..11627`)，预留 `11608..11671` | `zfp-l2b-wifi` 的隔离 VAP 钩子：同桥有两个及以上 `isolate 1`（`BR_ISOLATED`）VAP 时，按 SDT `0x65` 查源/目的 VAP 隔离位，隔离↔隔离在 PPU 内丢弃，隔离↔非隔离走硬件。实验性；原厂把隔离 Wi-Fi 交给 CPU（trap `0x21`）；未上台架验证 | 仅 npu 参数 `wifi_d21_isolated=Y`（默认 `N`）且同桥 ≥2 个隔离 VAP 时写入；默认关闭时从不写这段 |
| **`zfp-fttr`** | Zone E2A (`11316..11327`)<br>Zone E2A (`11328..11335`) | FTTR 主机 mini-OLT `UNI56`（`fttr0`）下行 SDT `0x0c` ZCAM DA→GEM 查表与 `0x0702` 封装；`11328..11335` 为上行硬件转发的 GEM CPU 尾（由 `zfp-rss` RX 哈希出口 `PC 8891` / `8903` 动态跳入） | 仅 FTTR 主机启用；GEM CPU 尾随 `zfp-fttr` 装载，RX 哈希布局校验通过才挂钩，摘钩后 100% 刷回 IDLE |
| **`zfp-fttr-mcgem`** | Zone E2A (`11352..11359`) | 原生组播复制发往 `UNI56` 的副本（SDT `0x0c` 未命中分支，`PC 11325` 跳入）按 DA 类型改写 GEM：组播用 `fttr_mc_gem`（默认 `0x0fff`，同原厂），广播/未知单播仍为 `0x0ffe`；队列仍为 Q4 | 仅 FTTR 主机启用；`fttr_mc_gem=0` 或模块参数 `fttr_mc_gem_boot=0` 时摘钩，PPU 重载时刷回 IDLE |
| **`zfp-mcast-route`**（实验性，默认关） | Zone E2A (`11360..11383`)；OEM `PC 1662`、`1837` 挂钩，`PC 1714` 改 clr=1 | 路由组播（ipmr MFC，入口为 WAN/PON）走原生复制，成员字带 bit 31：每个副本 SMAC 改为路由器 MAC、TTL 减 1 并更新 IPv4 校验和（照抄单播快转 `PC 187/188`、`235..242`）；TTL ≤ 1 的副本走 OEM 例外出口 `PC 4226`；`1714` 只写 `r15[0+:6]` 的默认组路径清掉 r15 高位。**原厂没有此卸载，自研，未经台架验证** | 模块参数 `mcast_route_hw=1`（默认 0）且存在路由组时才装载挂钩；为 0 时 PPU 里什么都不写；最后一个路由组移除后摘钩，PPU 重载时刷回 IDLE；其它模块不得再改 OEM 块 `1660..1663`、`1712..1715`、`1836..1839` |
| **`zfp-tun`** | Zone E2B (`11800..11855`) | 多 TUN 零 `sk_buff` XDP 直通（8 路流哈希记忆化归并 + `ptr_ring` 锁合并 + Per-NAPI IPv6 路由微缓存）与双栈 Fake-IP Bit-Trie 硬件分流 | `ZX279133` / `ZX279132` 随 `kmod-npu-tun` 动态启用（停用即 100% 刷回 IDLE） |
| **`zfp-frag`** | Zone E2B (`11856..11867`) | L3 MTU 检查与分片硬件协同处理 | `ZX279133` / `ZX279132` 全机型默认启用 |
| **`zfp-tun-class`** | Zone E2B (`11868..11879`) | 全端口 TCP TUN 旁路硬件预分类（置位独立 `META3 BIT(27)`，与 `TUN_HINT`/`L3_UNFRAG` 正交，尾部回放 `PC 8779` 接入 `ZFP_RSS2`） | 默认关闭；`tun_classify=1` 冷加载且随 `zfp-tun` 动态启停 100% 刷回 IDLE |

### 组播 / IPTV 硬件复制（补丁 740 + 750，包 `zte-mcast-offload`）

原则：原厂有的硬件路径才做。每一项标明来源，“原厂”给出原厂函数或 PC，“自研”是原厂没有、我们按 Linux 网桥语义补的（这些等台架和维护者确认）。

| 功能 | 来源 | 依据 / 说明 |
|---|---|---|
| SDT `0x0a/0x0b` 查组 → SDT `0x03` 成员 → DUP 复制 → SDT `0x0d` 出口 VLAN（740） | 原厂 | 原厂微码 PC 1486–1493 同样读 `r37[22+:10]` / `r36[9+:16]`；`switch.ko sw_add_igmp_addr_e8v4` 写同一张表 |
| Wi-Fi 按站点进组（成员字 `vport \| wcid<<8`，SDT `0x6f` 转单播） | 原厂 | `wltbl.ko wltblGetMulPort` 生成成员字，`switch.ko drv_get_igmp_portlist` 写入 SDT `0x03`；mt7916 `IgmpSnEnable=0`，原厂不靠 Wi-Fi 芯片 snooping |
| FTTR 组播副本用 GEM `0x0fff`（`fttr_mc_gem_boot` 默认 `0x0fff`） | 原厂 | `GetMulticastGemPortId` 固定 `0x0fff`；`np.ko miniolt_mul_table_set` 把 `0x0fff` 写进按目的口索引的 eRAM 表 `0x35` |
| zte-fttrd OMCI 给从猫建 `0x0fff`（`shared_gem`，`must=false`） | 原厂 | 原厂 OLT 侧 `omciCreateMulticastGEMPort`（ME 268）、`omciCreateMulticastIWTP`（ME 281）、`createMulticastAniMacBridgePort`（ME 47，TP type 6），实例都是 `0x0fff`；原厂 `omciDefaultConfigOfOnt` 不检查这一步的返回值（静态反汇编 `xpondrv`，未实机验证） |
| 从猫拒绝或超时 `0x0fff` 时跳过该步，在服务中的从猫有任何一台缺 `0x0fff` 就把 `fttr_mc_gem` 降到 `0x0ffd`，都恢复后改回（ubus `mc_gem_fallback`、每台 `mc_gem_0fff`） | **自研** | 原厂如何处理从猫的拒绝应答没有追到；下行组播只有一份副本、不能按从猫分 GEM，所以只能整体回退到每台从猫都有的 `0x0ffd`；未实机验证 |
| CPU 成员 = 端口 15 | 原厂（成员字） | `switch.ko get_sw_port_from_devname("CPU")` 返回 `0xf`；微码 unhit 动作 3 也置 `r15=0xf` |
| CPU 副本在 RX 只发给非硬件成员（`mcast_cpu_copy`，默认 1，用户 2026-12-19 决定） | **自研** | 原厂没有“这份已被硬件转发”的标记；我们按 (VID,S,G) 查 RCU 表后直接发给那些成员，不经网桥（绕过网桥 STP/隔离/ebtables） |
| `zfp-fttr-mcgem`：只有组播 DA 改用组播 GEM，广播/未知单播仍 `0x0ffe` | **自研**（GEM 值是原厂） | 原厂硬件路径对所有 DA miss 统一用 `0x0fff`，不分 DA 类型；我们保留 `0x0ffe` 给广播，PPU 块是新写的 |
| 有 PON 口的网桥默认开 snooping（`zte-mcast-offload`） | **自研** | 原厂 snooping 引擎在内核镜像里（`ioctl 0x89f0`，未解出），默认配置无法核对 |
| 网桥无 querier 时不装硬件组（5 s 重试） | **自研** | Linux 网桥无 querier 时泛洪全部端口；硬件只复制到 MDB 成员，会漏掉 report 被抑制的收端 |
| WAN/PON 口作 mrouter 口时不再阻止卸载；WAN/PON 口永远不当硬件成员 | **自研** | 双 VLAN IPTV 桥里 `pon.<vid>` 被 zte-iptv-ctl 钉成 mrouter；隔离改由 nft 桥表做，硬件副本不过 nft，所以硬件从不把流送回上行口 |
| **路由组播（ipmr / ip6mr）** | **默认留在 CPU**；补丁 751 留了实验性口子（`mcast_route_hw`，默认 0，未经台架验证，开启：`echo 1 > /sys/module/npu/parameters/mcast_route_hw`） | 原厂 `igmp_proxy` / `mld_proxy` 只用标准 `MRT_INIT`、VIF、`MRT_ADD_MFC` / `MRT6_ADD_MFC`（软件 ipmr）；所有原厂 `.ko` 里没有 ipmr/mroute/MFC 引用；原厂组播出口 ACL（`acl_multi_vltrans_*`）只有转发/队列/GEM、VLAN、DSCP 字段，没有改 SMAC、减 TTL |

### ZFP 指令槽「登记 · 注册 · 销毁」全生命周期开发铁律

任何涉及 PPU 微码新增、扩容或热切换的开发与 PR，**每次必须完整执行以下三步生命周期闭环**（严禁跳过任一环节）：

1. **登记（前置申请与台账同步）**：动代码前先核对四分区空闲池并填写 `ZFP` 指令槽申请表（严禁无账硬编码 `PC` 或新增旧式 `D-23+` 编号；非 `13-bit CBR/BREG` 直跳块严禁占入 `< 8192` 黄金预留区 `5748..8191`），变更合入时同步更新本表与 [`docs/new-device-and-pr-guide.md`](docs/new-device-and-pr-guide.md)。
2. **注册（编译期静态断言与原子挂载）**：在 `zx279133.h` / `zx279133-np.c` 中统一使用 `ZFP_<MOD>_PC` / `ZFP_<MOD>_WORDS` 宏注册，强制 **4 指令基本块对齐（`PC % 4 == 0`）** 并补齐防重叠、防越界 `static_assert`；运行期在 `np_ind_lock` 与 `PPU_CORE_AGCLK` 时钟门控下按硬件/DT 能力按需装载，严格遵循 **“先写入高地址跳板体并 `BIT(12)` 读回校验 → 再经 `-ESTALE` 原厂基线指令比对后原子覆写低地址 Hook `PC`”**。
3. **销毁（逆序摘钩排空与 `100% IDLE` 回收）**：当机型无对应外设（如 `0-WOE`、无 USB 显式禁 `&usb2/&usb3`、非 PON 路由、无 `ZX279201`）或运行期功能停用 / 模块卸载 / 互斥热切换（如 `zfp-l2b`、`zfp-sqm`、`zfp-tun`、`mtk ⊕ qca` WOE）时，必须严格按逆序安全销毁：**先将 Hook `PC` 原子还原为原厂指令 → `usleep_range(10, 20)` 排空在途微线程 → 将所属全部槽位 100% 擦写刷回确定性 `IDLE`（`0x0018000000000040ULL`）**，杜绝悬空跳转与死槽泄漏，并通过全拓扑离线仿真及实机 `zwrt-ppu-selftest --all` 核验。

---

> [!IMPORTANT]
> **Wi-Fi 驱动架构与机型实测状态说明**
> - **ZTE ZXHN G7615AV5 已完成实机测试验收**：默认内置原生开源 `mac80211/mt76`（`kmod-mt7915e` + `kmod-mt7916-firmware` + `wpad-openssl` + 只读 `zte-wlan-caldata`）与 0-CPU WOE / `zfp-l2b-wifi` 二层硬件桥接卸载，实机 `LAN ↔ 5GHz HE160` 连续 `1000s` 压测不断流（平均 `913 Mbits/sec`）；`2.5G lan1`（`ZX279201A` `UNI57` + `RTL8226B`）与 Combo PON（XG-PON / GPON / 10G-EPON）均已实测通过（下行 FTTR mini-OLT 暂未适配，已屏蔽未支持端口）。
> - **其余带 Wi-Fi 硬件的 PON 机型仍处于【测试 / 实机验证中】阶段**（**ZTE ZXHN G7615**、**Skyworth SK-D849N CU**、**ZTE ZXHN F7615UV3b**、**ZTE ZXHN F7615MV3**、**ZTE ZXHN F7615MV30**、**ZTE ZXHN G7615V2**、**ZTE ZXHN G7715V5**；其中 `F7615MV30` 已实机跑通 `sysupgrade` 落盘冷启、MT7916 WOE、2.5G/1G、双 USB 与 `zwrt-ppu-selftest 9/9 PASS`，仅待带纤验证 O5 注册），欢迎有真机的开发者提交 Issue 反馈（建议附 `zwrt-ppu-selftest --all`、`lspci`、`dmesg | grep -E 'pcie|woe|wifi|mt79|ath12k'`、`/sys/kernel/debug/zx279133_wifi`（单文件）与校准提取日志）。
> - **ZTE ZXHN G7715V5 已完成持久化 NAND、PON 与 USB 实机验证**：`16 MiB kernel @0x1700000` + `217 MiB UBI @0x2700000`，断电冷启动稳定；XG-PON O5 / LOID 认证 / PPPoE 与双路 USB xHCI 存储枚举已验证；`QCN9224` Wi-Fi 7 仍待修复。
> - **MT7916 Wi-Fi 6 架构统一为原生 `mac80211/mt76`**：仓库已全线退役树外闭源 `mtwifi`（`kmod-zte-mt7916-mtwifi`、`zte-mtwifi-support`、`luci-app-zte-mtwifi`），统一采用上游 `kmod-mt7915e` + 32 MiB `woe-ddr` 0-CPU WOE / `zfp-l2b-wifi` 硬件快转 + 只读 `zte-wlan-caldata`（`11-mt7916-caldata` 按需提取 `"wlan"` 分区校准）+ 标准 LuCI 无线管理（`09-zte-mt76-mac` 自动清理跨版本残留的旧 `mtwifi` 配置并派生出厂 BSSID）。
>   - **默认内置原生 `mt76`**：`G7615AV5`、`G7615A`、`F7615UV3b`、`F7615MV3`、`F7615MV30`、`G7615V2`、`G7615` 机型配置已默认装配 `kmod-mt7915e` + `kmod-mt7916-firmware` + `wpad-openssl` + `zte-wlan-caldata`，无需额外勾选（注：`G7615` 因 `ZX279132` 冷启动避让暂在 DTS 禁用 PCIe/WOE）。
>   - **按需启用（`SK-D849N CU`）**：底层已预留 PCIe RC、32 MiB `woe-ddr` 与 `"wlan"` 分区，可在 `.config` 追加 `CONFIG_PACKAGE_kmod-mt7915e=y`、`CONFIG_PACKAGE_kmod-mt7916-firmware=y`、`CONFIG_PACKAGE_wpad-openssl=y`、`CONFIG_PACKAGE_zte-wlan-caldata=y`（或在 `make menuconfig` 勾选）后执行 `make defconfig && make -j$(nproc)`。
> - **ZTE ZXHN G7615** 与 **ZTE ZXHN F7615MV3** 当前**暂仅产出 `initramfs.itb` 内存引导镜像**（`F7615MV3` 首阶段全闪存分区只读保护，待实机核验 `HYF2GQ4UTACAE` SPI-NAND 与 `133s` `bootm` 后再开放 `squashfs-sysupgrade.bin`）；**ZTE ZXHN G7715V5** 已产出 `squashfs-sysupgrade.bin`（`16 MiB kernel @0x1700000` + `217 MiB UBI @0x2700000`，全 UBI 布局、无原厂双系统后路；默认内置高通 `QCN9224` Wi-Fi 7 `kmod-ath12k` + `zfp-woe-qca` 与只读 `wlan` JFFS2 `caldata` 自动提取）。

---

## 核心特性

- **ZFP V4.0 三层全栈硬件转发架构**：标准 `nf_flow_table`（4 分片对称五元组保序队列 + `NF_FLOW_WANT_DEL` 零漏拆 + RCU 无锁终端绑定）→ `fnoffload.ko`（半字节无分支 CRC-32 + 邻居 MAC 变更精准淘汰 + `SE-DDR` 硬件发布屏障）→ `npu.ko` 三层架构，完整支持 IPv4/IPv6、`802.1ad+802.1Q` 双层 QinQ、`802.1p PCP` 优先级透传、PPPoE、NAT44 及 DS-Lite / 4in6（`zfp-tnl`）NPU 硬件隧道卸载；以下走 CPU、不在 NPU 硬件里（隧道部分按“原厂不硬件卸载就不做”的规则：已评估的原厂固件里能证明在硬件里的只有 DS-Lite / 4in6）：NAT66（默认关闭，`experimental_nat66=1` 才尝试卸载）、6in4 / 6rd / IPIP / GREv0（内核软件 `nf_flow_table` 两段式快转）以及 WireGuard / xfrm / OpenVPN / TUN / VXLAN（隧道网卡作为 flowtable 纯软件成员走软件快转），均由 CPU 逐包处理，原厂评估与证据见 `docs/tunnel-and-cpu-paths.md`（6in4 另有默认关闭的实验性硬件路径 `zfp-6in4`，未经实机验证）；IPsec AES-GCM/SM4 另由 BTTL SEC 硬件加解密，并实现 `ZX279133` 与 `ZX279132` 双 SoC 微码能力平权。
- **NPU Smart SQM v5 与 L7 应用流控**：全机型启用 32 MiB `se-ddr`、内联 `struct nf_conn` 无锁零驱逐 SQM 标签、1000 槽 PPU 纯 SRAM 硬件 DPI、`2,028` 桶 `PLCR-4K` `O(1)` 共享桶硬件限速、活跃端口单字 RED 遥测、内置 `ZOAF v2` 应用特征库、按应用/终端时长与流量配额管控及独立内存隔离守护 `sqm-npu-autorate`（默认 `experimental_sqm=0` 保持线速透传，开启时与 `4in6` 硬件隧道零冲突共存）。
- **TUN 零 `sk_buff` XDP 直通与同流归并加速**：`kmod-npu-tun` 替代标准 `kmod-tun`，提供 64 帧批量 XDP 直灌、8 路流哈希记忆化同流归并、`ptr_ring` 单锁合并、Per-NAPI 无锁 IPv6 路由微缓存与硬件 L4 校验和卸载，支持 Mihomo / Sing-box / Prism / Tailscale / EasyTier / ZeroTier / OpenVPN。
- **BTTL SEC / TRNG `64B` 安全零拷贝与 `Half-ZC` 硬件加解密**：支持 AES-GCM / CBC / CTR / CCM、SM4 / SM3、SHA1–512 等 26 项算法，严格守护 ARM64 `64B` Cacheline DMA 边界安全，提供非对齐原地加解密 `Half-ZC` 单拷贝快径与 PD0 位图批量回收，配套 `/dev/crypto`、OpenSSL 硬件引擎、kTLS 与 IPsec ESP GRO 卸载。
- **原生光猫 PON、10Gbps OMCI VLAN 翻译卸载与纯二层桥加速**：支持 10G XG-PON / 10G-EPON（G7615AV5 确认支持 GPON），实现 10Gbps OMCI `VLAN Translation` / `Untagged → PUSH_ANI` 全硬件卸载、原生 PLOAM/OMCI（含华为 OLT 兼容、16 位 Hex SN、自定义 PON MAC）、独立 `zte-pon-calibrate` 多芯片 BOSA 光校准及 `zfp-l2b` / `zfp-l2b-epon` 纯二层光猫桥硬件加速。
- **原生 `mac80211/mt76` Wi-Fi 6 与 Wi-Fi 7 0-CPU WOE 自愈硬件卸载**：全线采用上游开源 `kmod-mt7915e` + `wpad-openssl` + 只读 `zte-wlan-caldata` + 原生 LuCI 无线管理，联动 32 MiB `woe-ddr`、`zfp-woe-mtk`、`zfp-l2b-wifi`、`wifi_wcid_valid` 位图与下行 WMM 优先级恢复；同时在 G7715V5 上实验性适配 `QCN9224` Wi-Fi 7（`kmod-ath12k` + `zfp-woe-qca` + TX 池故障 SER 在线自愈状态机）。

---

## 支持机型

> 📘 **各机型 TTL 刷机教程、分区红线与新机型适配规范**：请参阅 [`docs/README.md`](docs/README.md)

在 `make menuconfig` 中依次选择：`Target System (ZTE SoCs)` → `Subtarget (ZX279133 based boards)` → `Target Profile`。

| 机型名称 | Target Profile | SoC / 内存 | 网口与光口硬件 | 闪存与分区方案 | 生成固件产物 |
| :--- | :--- | :--- | :--- | :--- | :--- |
| **ZTE ZXSLC SR1010** | `zte_zxslc-sr1010` | ZX279133 (双核 A53)<br>512 MiB | 1× 2.5G WAN + 4× 2.5G LAN (`RTL8372N` DSA 经 10GBase-R) + USB | 128 MiB SPI-NAND，保留原厂双槽 (`firmware-slot1/2` 各 41 MiB) + `Plugin/.owrt` 共享叠加层，可与原厂系统互切 | `squashfs-sysupgrade.bin`（原厂包格式）<br>`initramfs.itb` |
| **ZTE ZXSLC SR1010 Max** | `zte_zxslc-sr1010-max` | ZX279133 (双核 A53)<br>512 MiB | 同 SR1010 | 合并大空间单槽：`16 MiB` 纯 FIT `kernel` + `106 MiB` 共享动态 UBI（`ubi0:rootfs` + `ubi0:rootfs_data`） | `squashfs-sysupgrade.bin`<br>`initramfs.itb` |
| **ZTE ZXSLC SR7420**<br>*(问天 BE7200 MAX，Wi-Fi 7；[v4.0 已实测](docs/sr7420.md))* | `zte_zxslc-sr7420` | ZX279133 (双核 A53)<br>1 GiB（含 256 MiB CMA + 32 MiB WOE 预留） | 1× 10G SFP+（`eth4`，`XMAC1` 10GBASE-R）+ 3× 2.5G LAN + 1× 2.5G WAN（`RTL8372N` DSA）+ USB 3.0 + 2× `QCN6224` Wi-Fi 7（`ath12k` 识别为 QCN9274 hw2.0，`kmod-ath12k`，单 MAC/WSI MLO）+ 前面板红/白状态灯、3 块 RGB 灯板（`PY32F030` MCU）与 reset / WPS 按键 | 256 MiB SPI-NAND（`W25N02KV`），保留原厂双槽（A/B 各 80 MiB，A 槽原厂作回退）+ `Plugin` 64 MiB 共享 overlay（`Plugin/.owrt`）；原厂只读分区与版本头位置不变 | `squashfs-sysupgrade.bin`（原厂 vendor 包格式，首次由原厂 A 槽 `fw_flashing -f` 写入 B 槽）<br>`initramfs.itb`（可选） |
| **STAR SG350H**<br>*(兼容 SG351 / SG350 v1.1)* | `star_sg350h` | ZX279133 (双核 A53)<br>512 MiB | 10G XG-PON/10G-EPON 光口（`UX3361`/`UX3360`/`GN28L95`/`GN28L97` + EEPROM 校准，10G-EPON 需匹配兼容波长/速率光头）+ 1× 2.5G (`GPY211C`) + 3× 1G + USB | 兼容并行 NAND 与 SPI-NAND；`32 MiB` `zxboot` `kernel1` 纯 FIT 槽 + `211 MiB` 共享动态 UBI | `squashfs-sysupgrade.bin`<br>`initramfs.itb` |
| **CMDC HX5-9saLite**<br>*(OEM F627 V6.0)* | `cmdc_hx5-9salite` | ZX279133 (双核 A53)<br>512 MiB | 10G XG-PON/10G-EPON 光口（`UX3361` 校准，10G-EPON 需匹配兼容波长/速率光头）+ 1× 2.5G (`RTL8226`/`RTL8221B` @ MDIO1 PHY5) + 3× 1G + 双 USB | 兼容并行 NAND 与 SPI-NAND（256 MiB）：`32 MiB` `zxboot` `kernel1` 纯 FIT 槽（按本机 SOFT VID 匹配 `conf@00180491` / `conf@00180191` 及回退节点）+ `211 MiB` 共享动态 UBI | `squashfs-sysupgrade.bin`<br>`initramfs.itb` |
| **CMDC DCMG150**<br>*([测试 / 已实机点亮]，Combo PON + FTTR 下行 + Wi-Fi 6 网关；[已知问题](docs/ttl-flash-dcmg150.md#九已知问题))* | `cmdc_dcmg150` | ZX279133 (双核 A53)<br>512 MiB（含 32 MiB WOE 预留） | Combo PON 光口（GPON / XG-PON，纯 GPON OLT 启用 `dt-gpon-a0` SerDes 序列 + ZX279511 原生页校准）+ 1× 2.5G (`Motorcomm YT8821` C45 @ MDIO1 PHY5，挂 `ZX279201A` 伴随桥 RJ45 XMAC3，SSP0 接入、innerport XMAC0 走 10GBASE-R；同 G7615AV5) + 3× 1G + FTTR 下行 mini-OLT (`UX3326C` @ gpio0.9/0.10，`zte-fttrd`) + 16-bit 面板移位 LED + 默认内置 `MT7916` Wi-Fi 6（原生 `mt76` + `wpad-openssl`，`zte-wlan-caldata` 只读提取折叠在 parameter tags 的原厂 EEPROM） | 256 MiB 并行 Denali NAND：`32 MiB` `zxboot` `kernel1` 纯 FIT 槽（按 SOFT VID `0x02080002` 匹配 `conf@02080002` 及回退节点）+ `185 MiB` 拼接共享动态 UBI；尾部 `caldata` MTD 保存 EEPROM（`sysupgrade -n` 保留） | `squashfs-sysupgrade.bin`<br>`initramfs.itb` |
| **ZTE ZXHN F7005MV3** | `zte_f7005mv3` | ZX279133 (双核 A53)<br>512 MiB | 10G XG-PON/10G-EPON 光口（`GN28L96`/`GN28L97` 校准）+ 1× 2.5G (`RTL8221B`) + 3× 1G | 256 MiB SPI-NAND：`16 MiB` `kernel` + `233 MiB` 共享动态 UBI | `squashfs-sysupgrade.bin`<br>`initramfs.itb` |
| **ZTE ZXHN F7005TV3**<br>*(中国电信无 Wi-Fi 光猫，vid=4)* | `zte_f7005tv3` | ZX279133 (双核 A53)<br>512 MiB | 10G-EPON/XG-PON 光口（`GN28L97` @ I2C1，自动读取 `bob_GN28L96_{epon,gpon}.bin` 校准）+ 1× 2.5G (`RTL8221B-VB-CG` @ MDIO0 PHY1) + 3× 1G | 256 MiB SPI-NAND：`16 MiB` `kernel`（`@ 0x1700000`）+ `216 MiB` 共享动态 UBI（前 23 MiB 原厂分区与尾部 1 MiB BBT 只读保留） | `squashfs-sysupgrade.bin`<br>`initramfs.itb` |
| **ZTE ZXHN G7615**<br>*([测试 / 未实机验证]，兼容 CU / CT)* | `zte_g7615` | ZX279132 (四核 A53)<br>512 MiB（含 32 MiB WOE 预留） | 10G XG-PON/10G-EPON 光口（自动读取 CU/CT `bob_GN28L95_{gpon,epon}.bin` 双制式校准）+ 1× 2.5G (`RTL8221B`) + 3× 1G + USB + MT7916 Wi-Fi 6（默认装配原生 `mt76`，DTS 因 `ZX279132` 冷启动避让暂禁 PCIe/WOE） | SPI-NAND：`8 MiB` `kernel` + 共享动态 UBI（64-bit FIT `conf@132SG`；分区待 webuboot 方案定型） | `initramfs.itb`（`sysupgrade.bin` 暂缓生成） |
| **ZTE ZXHN G7615A**<br>*(中国移动/联通 `vid=139`，已实机验持久化/`sysupgrade`/Wi-Fi/USB)* | `zte_g7615a` | ZX279132 (四核 A53)<br>512 MiB（含 32 MiB WOE 预留） | 双 BoB 上行光口（主 10G `GN28L95` @ I2C0 + 辅 2.5G `GN25L95` @ GPIO-I2C `SCL=14/SDA=13`，自动读取 `parameter tags` 双路校准；下行外置 FPGA FTTR mini-OLT 暂不适配）+ 1× 2.5G (`RTL8221B` @ MDIO0 PHY1) + 3× 1G + 16-bit 74HC595 面板移位 LED + 1× USB 3.0 + 1× USB 2.0 + 默认内置原生 `MT7916` Wi-Fi 6（`mac80211/mt76` + `zfp-woe-mtk` + 只读 `zte-wlan-caldata`） | 256 MiB SPI-NAND（Syzygy `prod-single-104`）：前 `13 MiB` 原厂引导/校准分区与尾部 `1 MiB` BBT 只读保留 + `12 MiB` FIT `kernel` + `1 MiB` RO `bootmeta` + `104 MiB` `rootfs` UBI + `125 MiB` `rootfs_data` UBIFS | `squashfs-sysupgrade.bin`<br>`initramfs.itb` |
| **ZTE ZXHN G7615AV5**<br>*(vid=104，FTTR 主网关，已实测)* | `zte_g7615av5` | ZX279133 (双核 A53)<br>512 MiB（含 32 MiB WOE 预留） | 上行 Combo PON 光口（`GN28L95` BOSA @ I2C0，默认 10G XG-PON，支持 GPON / 10G-EPON）+ `ZX279201A` 伴随桥 10GBASE-R `UNI57` 硬件卸载 1× 2.5G (`RTL8226B` @ MDIO0 PHY1) + 3× 1G + 双 USB + 16-bit 面板移位 LED + 默认内置原生 `MT7916` Wi-Fi 6（`mac80211/mt76` + `zfp-woe-mtk` / `zfp-l2b-wifi` + 只读 `zte-wlan-caldata` + 原生 LuCI 管理；下行 FTTR mini-OLT 暂未适配） | 256 MiB SPI-NAND：`16 MiB` `kernel`（`@ 0x1700000`）+ `217 MiB` 共享动态 UBI（前 23 MiB 原厂分区只读保留） | `squashfs-sysupgrade.bin`<br>`initramfs.itb` |
| **Skyworth SK-D849N CU**<br>*([测试 / 未实机验证]，中国联通 ONU，vid=2/TDY09)* | `skyworth_sk-d849n-cu` | ZX279133 (双核 A53)<br>512 MiB（含 32 MiB WOE 预留） | 10G XG-PON/10G-EPON 光口（`GN28L95`/`UX3361` BOSA，自动读取 `wlan` / `parameter tags` 校准）+ 1× 2.5G (`RTL8221B-VB-CG` @ MDIO1 PHY5) + 3× 1G + 双 USB + MT7916 Wi-Fi 6（可选原生 `mt76` + `zte-wlan-caldata`） | 256 MiB SPI-NAND，保留原厂分区序与偏移：`22 MiB` `kernel` + `224 MiB` 共享动态 UBI（`u-boot`/`parameter tags`/`others`/`wlan` 只读保留） | `squashfs-sysupgrade.bin`<br>`initramfs.itb` |
| **Skyworth SK-D840N**<br>*(中国移动无 Wi-Fi ONU，vid=5/TDY0A)* | `skyworth_sk-d840n` | ZX279133 (双核 A53)<br>512 MiB | 10G XG-PON/GPON/10G-EPON 自适应光口（`UX3361` 等多 BOSA 自适应，自动读取 `wlan` / `usercfg` / `parameter tags` 校准）+ 1× 2.5G (`RTL8226`/`RTL8221B` @ MDIO1 PHY5) + 3× 1G + 双 USB | 256 MiB SPI-NAND（`GD5F2GM7UExxG` / `Unim` / `Winbond` 等多批次）：`32 MiB` `zxboot` `kernel1` 纯 FIT 槽（`conf@133`）+ `196 MiB` 拼接共享动态 UBI（`boot`/`others`/`parameter tags`/`usercfg`/`middleware`/`wlan` 只读保留） | `squashfs-sysupgrade.bin`<br>`initramfs.itb` |
| **Skyworth SK-D847N**<br>*(中国移动 Wi-Fi 6 ONU，vid=2/TDY09)* | `skyworth_sk-d847n` | ZX279133 (双核 A53)<br>512 MiB（含 32 MiB WOE 预留） | 10G XG-PON/GPON/10G-EPON 自适应光口（自动读取 `wlan` / `usercfg` / `parameter tags` 校准）+ 1× 2.5G (`RTL8221B-VB-CG` @ MDIO1 PHY5) + 3× 1G + 双 USB + 默认内置原生 `MT7916` Wi-Fi 6（`mac80211/mt76` + `zfp-woe-mtk` + 只读 `zte-wlan-caldata`） | 256 MiB SPI-NAND：`32 MiB` `zxboot` `kernel1` 纯 FIT 槽（`conf@133`）+ `196 MiB` 拼接共享动态 UBI（`boot`/`others`/`parameter tags`/`usercfg`/`middleware`/`wlan` 只读保留） | `squashfs-sysupgrade.bin`<br>`initramfs.itb` |
| **ZTE ZXHN F7615UV3b**<br>*([测试 / 实机验证中]，中国联通 FTTR 主网关，vid=63)* | `zte_f7615uv3b` | ZX279133 (双核 A53)<br>512 MiB（含 32 MiB WOE 预留） | 10G XG-PON/GPON/10G-EPON 自适应光口（`GN28L97` 等多 BOSA 自适应，I2C1 自动读取 `parameter tags` / `usercfg` 校准）+ 1× 2.5G (`RTL8221B`/`RTL8226B`/`ZX279051` @ MDIO0 PHY1 自动探测) + 3× 1G + 前面板 LAN1–4 LED + 双 USB + 默认内置原生 `MT7916` Wi-Fi 6（`mac80211/mt76` + `zfp-woe-mtk` + 只读 `zte-wlan-caldata`；下行 FTTR mini-OLT 暂未适配） | 256 MiB SPI-NAND：`16 MiB` `kernel`（`@ 0x1700000`）+ `216 MiB` 共享动态 UBI（前 23 MiB 原厂校准分区与尾部 1 MiB BBT 只读保留） | `squashfs-sysupgrade.bin`<br>`initramfs.itb` |
| **ZTE ZXHN F7615MV3**<br>*([测试机型 / 未实机验证]，中国移动 Wi-Fi 6 光猫，vid=29)* | `zte_f7615mv3` | ZX279133 (双核 A53)<br>512 MiB（含 32 MiB WOE 预留） | 10G XG-PON/GPON/10G-EPON 自适应光口（`GN28L96`/`GN28L97` 等多 BOSA 自适应，I2C1 自动读取 `parameter tags` / `usercfg` 校准）+ 1× 2.5G (`RTL8226B`/`RTL8221B`/`ZX279051` @ MDIO0 PHY1 自动探测) + 3× 1G + 候选 LAN1–4 LED + 双 USB + 默认内置原生 `MT7916` Wi-Fi 6（`mac80211/mt76` + `zfp-woe-mtk` + 只读 `zte-wlan-caldata`） | 256 MiB SPI-NAND：规划前 23 MiB 原厂分区（含 `middle`）与尾部 1 MiB BBT 只读保留 + `16 MiB` `kernel`（`@ 0x1700000`）+ `216 MiB` `ubi`（首阶段全分区只读保护） | `initramfs.itb`（首阶段仅内存引导） |
| **ZTE ZXHN F7615MV30**<br>*(中国移动 Wi-Fi 6 光猫，vid=83，已实机验刷机/Wi-Fi/USB；O5 待带纤实测)* | `zte_f7615mv30` | ZX279133 (双核 A53)<br>512 MiB（含 32 MiB WOE 预留） | 10G XG-PON/GPON/10G-EPON 自适应光口（`GN28L97` 多 BOSA 自适应，I2C1 自动读取 `parameter tags` / `usercfg` 校准）+ 1× 2.5G (`RTL8221B-VB-CG` @ MDIO0 PHY1) + 3× 1G + Reset/WPS 按键与前面板 LED + 双 USB（USB3 5Gbps / USB2 480Mbps 实测）+ 默认内置原生 `MT7916` Wi-Fi 6（`mac80211/mt76` + `zfp-woe-mtk` + 只读 `zte-wlan-caldata`） | 256 MiB SPI-NAND：`16 MiB` `kernel`（`@ 0x1700000`）+ `217 MiB` 共享动态 UBI（前 23 MiB 含 `middle` 原厂分区只读保留；已实机验 `sysupgrade` 与冷启） | `squashfs-sysupgrade.bin`<br>`initramfs.itb` |
| **ZTE ZXHN G7615V2**<br>*([测试 / 未实机验证]，中国联通 FTTR 主网关，vid=77)* | `zte_g7615v2` | ZX279133 (双核 A53)<br>512 MiB（含 32 MiB WOE 预留） | 10G XG-PON/GPON/10G-EPON 自适应光口（`GN28L97` 等多 BOSA 自适应，I2C0 自动读取 `parameter tags` / `usercfg` 校准）+ 1× 2.5G (`RTL8226B`/`RTL8221B` @ MDIO0 PHY1) + 3× 1G + 双 USB + 默认内置原生 `MT7916` Wi-Fi 6（`mac80211/mt76` + `zfp-woe-mtk` + 只读 `zte-wlan-caldata`；下行 FTTR mini-OLT 暂未适配） | 256 MiB SPI-NAND：`16 MiB` `kernel`（`@ 0x1700000`）+ `216 MiB` 共享动态 UBI（前 23 MiB 原厂校准分区与尾部 1 MiB BBT 只读保留） | `squashfs-sysupgrade.bin`<br>`initramfs.itb` |
| **ZTE ZXHN F7015UV3b**<br>*([测试 / 未实机验证]，中国联通无 Wi-Fi 光猫，vid=80)* | `zte_f7015uv3b` | ZX279133 (双核 A53)<br>512 MiB | 10G XG-PON/GPON/10G-EPON 自适应光口（`GN28L97` 等多 BOSA 自适应，I2C1 自动读取 `parameter tags` / `usercfg` 校准）+ 1× 2.5G (`RTL8221B`/`RTL8226B` @ MDIO0 PHY1) + 3× 1G + 双 USB | 256 MiB SPI-NAND：`16 MiB` `kernel`（`@ 0x1700000`）+ `216 MiB` 共享动态 UBI（前 23 MiB 原厂校准分区与尾部 1 MiB BBT 只读保留） | `squashfs-sysupgrade.bin`<br>`initramfs.itb` |
| **ZTE ZXHN F7015MV3**<br>*([测试 / 待实机反馈]，中国移动无 Wi-Fi 光猫，vid=2)* | `zte_f7015mv3` | ZX279133 (双核 A53)<br>512 MiB | 10G XG-PON/GPON/10G-EPON 自适应光口（`GN28L97` 等多 BOSA 自适应，I2C1 自动读取 `parameter tags` / `usercfg` 校准）+ 1× 2.5G (`RTL8226B` @ MDIO0 PHY1) + 3× 1G + 1× USB 2.0 + 1× USB 3.0 | 256 MiB SPI-NAND：`16 MiB` `kernel`（`@ 0x1700000`）+ `216 MiB` 共享动态 UBI（前 23 MiB 含 `middle` 原厂分区与尾部 1 MiB BBT 只读保留） | `squashfs-sysupgrade.bin`<br>`initramfs.itb` |
| **ZTE ZXHN G7715V5**<br>*([持久化已实机验证]，中国移动 FTTR Wi-Fi 7 主网关)* | `zte_g7715v5` | ZX279133 (双核 A53)<br>512 MiB（含 96 MiB CMA + 32 MiB WOE 预留） | 10G XG-PON/GPON/10G-EPON 自适应光口（`GN28L97` BOSA @ I2C0）+ `ZX279201` 伴随桥（10GBASE-R 承载 1× 2.5G `RTL8221B` `lan1` 及可选 FTTR `mini-olt`）+ 3× 1G + 双 USB（xHCI `&usb2`/`&usb3`）+ `QCN9224` Wi-Fi 7（默认 `kmod-ath12k` + `zfp-woe-qca`） | 256 MiB SPI-NAND：`16 MiB` `kernel`（`@ 0x1700000`）+ `217 MiB` 共享动态 UBI（`@ 0x2700000`；前 23 MiB 原厂分区只读，原厂双系统槽已并入 UBI） | `squashfs-sysupgrade.bin`<br>`initramfs.itb` |
| **CMCC FXM6000**<br>*([测试 / 未实机验证]，中国移动繁星 FTTR Wi-Fi 6 主网关)* | `cmcc_fxm6000` | ZX279133 (双核 A53)<br>512 MiB（含 32 MiB WOE 预留） | 1× 2.5G `Motorcomm YT8821C`（C45 @ MDIO1 PHY5，复位 `gpio1.6`，`ZX279201` 伴随桥）+ 3× 1G + 1× USB 3.0（双 xHCI）+ `MT7916` Wi-Fi 6（默认原生 `mt76` + `zte-wlan-caldata`）+ 上行 XG-PON BOSA @ I2C0 + FTTR 下行 `ZX279201`+`UX3326` BoB（`fttr0`）+ 12 路 GPIO LED + `YT8821C` `LED0`（2.5G `lan1` 口灯）/ 3 路 GPIO 按键 | 256 MiB **并行 Denali NAND**：`zxboot-ubi` 双段拼接 UBI（`ubiconcat0` 32 MiB 回收原 `kernel0` + `ubiconcat1` 153.375 MiB 合并 `phoneapp0/1`/`osgi0/1`/`plugin_data`，共 185.375 MiB）+ `kernel1` 32 MiB pure-FIT 槽；`boot`/`others`/`parameter tags`/`usercfg`/`middleware`/`wlan`/`GN25L95_datas` 只读，尾部 10 MiB 未分配 | `squashfs-sysupgrade.bin`<br>`initramfs.itb` |

---

## 插件与软件包支持情况

### 1. 默认随机型自动选装

通过标准 `target.mk`、`DEVICE_PACKAGES` 与 `target/linux/zte/image/Config.in` 自动按板型装配，无需手动维护包列表：

| 类别 | 软件包 / 插件 | 适用机型 | 说明 |
| :--- | :--- | :--- | :--- |
| **NPU 核心驱动** | `kmod-zte-npu`、`kmod-zte-fnoffload`、`kmod-npu-tun` | 全部机型 | NPU 硬件转发、flowtable 卸载与 XDP 加速 TUN 驱动（替代 `kmod-tun`） |
| **板级网络驱动** | `kmod-zte-rtl8372n` | SR1010 / SR1010 Max / SR7420 | RTL8372N DSA 交换机与 10G Conduit 驱动 |
| **板级光口驱动** | `kmod-zte-direct-ge`、`kmod-zte-npu-pon` | SG350H / HX5-9saLite / F7005MV3 / F7005TV3 / G7615 / G7615A / G7615AV5 / SK-D849N CU / SK-D840N / SK-D847N / F7615UV3b / F7615MV3 / F7615MV30 / G7615V2 / F7015UV3b / F7015MV3 / G7715V5 | 直连千兆口（`zx279133-ge.ko`）与原生 PON 光口驱动 |
| **核心控制与加密** | `zte-core`、`zte-client-limits`、`zte-wan-ports`、`zx-sec-ctl`、`libopenssl-devcrypto`、`kmod-tls` | 全部机型 | 解耦后的域独立控制工具（`/dev/zx279133-ctl` 二进制 `ioctl`）、`zwrt-ppu-selftest` ZFP 自检、BTTL SEC/kTLS 硬件加速 |
| **NPU SQM / DPI** | `npu-qos`、`sqm-npu-policy`、`luci-app-zte-sqm` | 全部机型 | NPU Smart SQM v5、ZOAF v2 应用识别/限速/配额、客户端行为统计与 `sqm-npu-autorate` |
| **原生 PON 管理** | `zte-pon-tools`、`luci-app-zte-pon` | SG350H / HX5-9saLite / F7005MV3 / F7005TV3 / G7615 / G7615A / G7615AV5 / SK-D849N CU / SK-D840N / SK-D847N / F7615UV3b / F7615MV3 / F7615MV30 / G7615V2 / F7015UV3b / F7015MV3 / G7715V5 | PON O1–O5 状态、光功率 DDM、独立 `zte-pon-calibrate` BOSA 校准、OMCI、SN/MAC 修改与脱敏诊断导出 |
| **原生 Wi-Fi 驱动** | `kmod-mt7915e`、`kmod-mt7916-firmware`、`wpad-openssl`、`zte-wlan-caldata`（MT7916）；`kmod-ath12k`、`ath12k-firmware-qcn9274`、`wpad-openssl`（QCN6224/QCN9224） | G7615AV5 / G7615A / SK-D847N / F7615UV3b / F7615MV3 / F7615MV30 / G7615V2 / G7615；G7715V5 / SR7420 | 上游开源 `mac80211/mt76`（`zfp-woe-mtk` + `zfp-l2b-wifi`）与 `ath12k` Wi-Fi 7 驱动、只读 `"wlan"` 校准提取及原生 LuCI 无线管理 |
| **双槽切换管理** | `zte-fwslot`、`zte-sr1010-shared-overlay`、`luci-app-zte-fwslot` | SR1010（双槽）/ SR7420 | SR1010 原厂/ZWRT 双槽切换与 `Plugin/.owrt` 共享叠加层（`SR1010 Max` 仅保留 `zte-fwslot`）；SR7420 以 A 槽原厂作回退，支持 T1 trial / `bootfail` 两级回退与 `Plugin/.owrt` 共享 overlay |
| **基础 LuCI 与系统** | `luci-base`、`luci-mod-admin-full`、`luci-app-firewall`、`luci-theme-design`、`luci-theme-bootstrap`、`luci-app-cpufreq`、`autocore`、`firewall4` | 全部机型（例外见说明） | 完整 LuCI Web 管理（默认 Design 主题与中文界面）、防火墙、CPU 调频与硬件流表状态；ZWRT-Mod 发布的 G7615AV5 Full / Lite 固件不含 `cpufreq` / `luci-app-cpufreq`（没有 CPU 调频，以 Release 附带的 `.manifest` 为准；去除是在发布用的构建配置里做的，ZWRT-G7615AV5 仓库的构建脚本把这几个包设为 not set；本仓库 zx279133 默认包仍含 `cpufreq` 与 `luci-app-cpufreq`，按默认配置自行编译 AV5 会带上）；G100P 发布固件含 `cpufreq` 与 `luci-app-cpufreq`；G100S-17N3 迁移镜像（`zte_g100s-17n3-migrate`）去掉了 `luci-app-cpufreq` |

### 2. 仓库内置可选插件（`make menuconfig` 按需勾选）

| 插件 / 软件包 | 目录位置 | 功能说明 |
| :--- | :--- | :--- |
| **`luci-app-zte-iptv`**<br>*(含 `zte-iptv-omcproxy`、`zte-iptv-msd`)* | `package/zte/` | ZTE 专用 IPTV 管理：支持纯二层桥接（联动 `zfp-l2b` 硬件加速）、纯 `fw4` IGMPv2/v3 & MLDv2 组播代理、以及组播/FCC/RTSP 转 HTTP 单播（MSD Hub） |
| **`luci-app-prism`** | `package/fxfall/luci-app-prism` | 轻量级透明代理路由与 NPU TUN 直通控制器，支持大陆 CIDR 分流（保活硬件流表）、预留内存 Fake-IP 持久化及 NPU/SEC 状态监控 |
| **`luci-app-flowproxy`** | `package/fxfall/luci-app-flowproxy` | FlowProxy 流量分流管理界面 |
| **`dae`** | `package/network/services/dae` | eBPF 高性能透明代理服务（v2.1.1） |
| **`mcfast`** | `package/network/services/mcfast` | 基于 eBPF 的组播入口快速转发服务 |
| **`luci-app-fwupdate`** / `fwupdate` | `package/utils/` | GitHub Releases 固件版本检测与在线升级插件 |
| **`luci-app-lxc`** | `package/utils/luci-app-lxc` | LXC 容器 Web 管理界面 |
| **`luci-theme-aerowrt`** | `package/utils/luci-theme-aerowrt` | AeroWRT 主题 |

---

## 编译指南（标准 ImmortalWrt 流程）

### 1. 环境准备（Debian / Ubuntu Linux）

```bash
sudo apt update -y
sudo apt install -y ack antlr3 asciidoc autoconf automake autopoint binutils bison build-essential \
  bzip2 ccache clang cmake cpio curl device-tree-compiler ecj fastjar flex gawk gettext gcc-multilib \
  g++-multilib git gnutls-dev gperf haveged help2man intltool lib32gcc-s1 libc6-dev-i386 libelf-dev \
  libglib2.0-dev libgmp3-dev libltdl-dev libmpc-dev libmpfr-dev libncurses-dev libpython3-dev \
  libreadline-dev libssl-dev libtool libyaml-dev libz-dev lld llvm lrzsz mkisofs msmtp nano \
  ninja-build p7zip p7zip-full patch pkgconf python3 python3-pip python3-ply python3-docutils \
  python3-pyelftools qemu-utils re2c rsync scons squashfs-tools subversion swig texinfo uglifyjs \
  upx-ucl unzip vim wget xmlto xxd zlib1g-dev zstd
```

> ARM64 Linux 主机（如 Debian Trixie arm64）可省略 `gcc-multilib`、`g++-multilib`、`lib32gcc-s1`、`libc6-dev-i386`。

### 2. 拉取与安装 Feeds

```bash
./scripts/feeds update -a
./scripts/feeds install -a
```

### 3. 配置目标机型并编译

方式一：交互式 `menuconfig`（推荐）

```bash
make menuconfig
# Target System -> ZTE SoCs
# Subtarget     -> ZX279133 based boards
# Target Profile -> 选择 SR1010 / SR1010 Max / SR7420 / SG350H / HX5-9saLite / F7005MV3 / F7005TV3 / G7615 / G7615A / G7615AV5 / SK-D849N CU / SK-D840N / SK-D847N / F7615UV3b / F7615MV3 / F7615MV30 / G7615V2 / F7015UV3b / F7015MV3 / G7715V5
# （可选）Target Images -> ramdisk 以同时生成 initramfs.itb

make download -j$(nproc)
make -j$(nproc)
```

方式二：命令行快速生成单板 `.config`

```bash
cat > .config <<'EOF'
CONFIG_TARGET_zte=y
CONFIG_TARGET_zte_zx279133=y
CONFIG_TARGET_zte_zx279133_DEVICE_star_sg350h=y
EOF
# 可替换为: zte_zxslc-sr1010 | zte_zxslc-sr1010-max | zte_zxslc-sr7420 | star_sg350h | cmdc_hx5-9salite | cmdc_dcmg150 | zte_f7005mv3 | zte_f7005tv3 | zte_g7615 | zte_g7615a | zte_g7615av5 | skyworth_sk-d849n-cu | skyworth_sk-d840n | skyworth_sk-d847n | zte_f7615uv3b | zte_f7615mv3 | zte_f7615mv30 | zte_g7615v2 | zte_f7015uv3b | zte_f7015mv3 | zte_g7715v5

make defconfig
make -j$(nproc)
```

编译完成后，固件镜像位于 `bin/targets/zte/zx279133/`。

> **SR7420 不是开箱即用构建**：仓库不包含 `sr7420-uboot.bin` 与 `sr7420-header.bin`；构建前请按 [docs/sr7420.md](docs/sr7420.md) 的“一·补”节从外部获取两个文件并校验 SHA256，然后以 `SR7420_UBOOT_BIN=/path/sr7420-uboot.bin SR7420_HEADER_BIN=/path/sr7420-header.bin make` 构建；未提供环境变量时自动跳过生成 `sysupgrade.bin`（不影响多机型/CI 构建）。

---

## 测试接口、故障诊断与 Issue 提交规范

ZWRT v4.0（`ZFP V4.0`）随固件内置了一整套一站式自检与分域原生测试工具，**提交任何 Issue 前请务必先在设备 SSH 终端运行下述测试接口并粘贴输出**（仅凭截图或“上不了网 / 跑不满速 / 掉线”一句话描述无法定位硬件加速层根因）。

### 1. 核心必跑一键自检接口：`zwrt-ppu-selftest`（ZFP V4.0 内置）

所有固件默认在 `/usr/sbin/zwrt-ppu-selftest` 内置四分区 `ZFP V4.0` 全自动硬件自检命令，会自动识别当前设备画像（`ZX279133/ZX279132`、`DSA / 直连 ONU / ZX279201 伴随桥`、`0-WOE / mt76 / ath12k`、`PON`、`USB`、`BTTL SEC`）并逐域输出 `PASS / FAIL / SKIP` 矩阵：

```bash
# 默认全量自检（推荐提 Issue 时首先执行：覆盖全部 10 个测试域 + 网关流量探测 + zfp-sqm 无损热切换测试）
zwrt-ppu-selftest --all

# 导出单行结构化 JSON 汇总报告（提 Issue 必贴！与 --all 组合可拿到全量探测结果）
zwrt-ppu-selftest --all --json

# 其他可选参数：
zwrt-ppu-selftest --quick         # 纯只读毫秒级快速巡检（不发探测包、不触发动态热切换，适合业务高峰期采样）
zwrt-ppu-selftest --json          # 单独执行时等同 --quick（只读，不触发探测/热切换），仅改变输出格式
zwrt-ppu-selftest --live-traffic  # 单独执行 ZCAM 硬件流表命中与 BMU 缓冲池（bppe_cnt + bppi_cnt）零泄漏审计
zwrt-ppu-selftest --toggle-test   # 单独执行 NPU-SQM (zfp-sqm) 运行期动态挂载/卸载与无损恢复测试
```

`zwrt-ppu-selftest` 覆盖的 10 个测试域说明：
1. **`1.zfp-rss-esp-tnlrss`**：`npu.ko` 微码版本、Zone E1 `zfp-rss`、Zone G `zfp-esp`、隧道内层对称散列 `zfp-tnl-rss`、Zone E2 `zfp-frag`（`ZX279132` 同步校验 `PC 8972..9063` 冷启动 SPR 清零序言与双 SoC 平权模块装载状态）；
2. **`2.zfp-wifi-woe-overlay`**：`zx279133_wifi` 状态核验——`zfp-wifi` 无线快转槽位为全机型常驻；`0-WOE` 机型要求导出字段 `d16/d17/d21` 为 0 且 `woe_present=0`，`mt76` / `ath12k` 机型校验各自 WOE 覆盖区；
3. **`3.zfp-pppoe-tnl-acl`**：WAN 双栈 PPPoE/IPoE、`zfp-tnl` 单/双趟 `4in6` & `PPPoE+4in6`（`tun_4in6_pppoe`）及 `zfp-acl` 源 MAC 限速门控（读取 `zx279133-wanid` 记录并统计 `pppoe`/`4in6` 条数）；DS-Lite / MAP-E / IPIP6 配了 1–255 的数字 `encaplimit`（会多出 8 字节目的选项头，隧道只能走 CPU）时判 FAIL，`dhcpv6` 的 `encaplimit_dslite` / `encaplimit_map` 只在隧道真的建起来后才算；推荐值只有 `ignore`（`0` 虽能卸载，但 CPU 路径仍会加 limit=0 的选项头）；
4. **`4.fnoffload-ZCAM-BMU`**：`fnoffload.ko` ZCAM 硬件流表、IPv6 地址/前缀变更与邻居 MAC 更新流表驱逐，以及 `zx279133-tm` BMU 页池（`bppe_cnt + bppi_cnt`，漂移 `<= 128`）零泄漏审计；
5. **`5.zfp-omci-PON-SerDes`**：PON SerDes 声明式 HAL、Zone E1 `PC 8944` `zfp-omci` IDM 队列零阻塞及光模块健康检查（读取 `zx279133_pon/status` 的 `mode/init_stage/onu_state/pll_locked/rx_los` 等）；
6. **`6.zfp-l2b-x2g5-mesh`**：去型号化 `zx279133-ge`、`zfp-l2b` / `zfp-l2b-epon` / `zfp-l2b-wifi` 二层桥接状态（读取 `zx279133-l2br` 的 `ppu_armed` 等）与 `ZX279201` `zfp-x2g5` / `zfp-mesh` 通路；
7. **`7.zfp-sqm-split-ELFs`**：`zfp-sqm`（`PC 10800`）无损热重载、USCH 硬件队列遥测与 7 包解耦套件核心 ELF（`sqm-npu-ctl`/`sqm-npu-autorate`/`npu-qos`/`zte-client-limits`/`zte-wan-ports`/`zte-core`）完整性核验；
8. **`8.zfp-tun-Prism`**：读取 NPU 平台设备的 `npu_tun` 属性，只有 TUN 硬件分流已启用、已绑定 TUN 设备且 Zone E2 `PC 11800` `zfp-tun` 程序已武装（`ppu_armed=1`）才判 PASS，并列出 `rx_xmit_packets` / `rx_fallbacks` / `rx_ring_drops`；仅加载 `tun` 模块不算通过；
9. **`9.zfp-usb-BTTL-SEC`**：DT `xHCI` 门控 `zfp-usb`（读取单文件 `zx279133-usb` 的 `d22_pc=11136..11163` 与 `rx_ppu_pkts` / `rx_punt_pkts`）与 `/dev/zx279133-sec`、`/proc/crypto` 硬件加解密引擎健康检查；
10. **`10.flowtable-hw-share`**：`/proc/net/nf_flowtable_summary` 的 `hw/connections` 占比、`/proc/net/nf_flowtable_hw` 各方向 `state=` 统计与未卸载原因（`reason=`，取前 5 条），以及 `fnoffload` 控制节点 `summary` 的 `submitted/refused/ikey/ddr/zcam`；`nf_flowtable_hw` 由内核一次性整份生成，连接数超过 4096（环境变量 `ZWRT_SELFTEST_FT_SCAN_MAX` 可改）时不逐方向扫描，只按占比和 `refused` 判定（`dirs_scanned=false`）；没有任何流进硬件、出现 `unsupported` / `quarantined` 方向或 `refused > 0` 时判 FAIL（`--json` 另输出 `flowtable` 对象）。

### 2. 分模块专项测试接口速查表（按故障类别选跑）

| 故障类别 | 专用 CLI 测试命令（7 包解耦独立工具） | 内核 DebugFS / 状态节点 |
| :--- | :--- | :--- |
| **PON 光口注册 / O5 状态 / 光衰校准** | `zte-ponctl status`、`zte-ponctl status --json`<br>`zte-ponctl ddm`（光功率/温度/偏置电流）<br>`zte-ponctl datapath`、`zte-ponctl omci-dump`<br>`zte-pon-calibrate`（独立 BOSA 校准器）<br>**`zte-onu-diag snapshot`**（打印现场文本快照，公开前需自行脱敏） | `/sys/kernel/debug/zx279133_pon/status`、`/sys/kernel/debug/zx279133_pon/hw_regs`<br>`/tmp/run/zte-pon-calib.state` |
| **纯二层光猫桥 / IPTV 桥 / 2.5G 伴随口** | `zte-ponctl l2br --json`<br>`zte-onu-bridge-test`<br>`zte-miniolt-ctl`（`ZX279201` 伴随桥状态） | `/sys/kernel/debug/zx279133-l2br`（单文件，含 `ppu_armed` 等；`punt[k]` 行是 CPU 上送原因计数，见表下说明）<br>`/sys/bus/spi/drivers/zx279201/*` |
| **WAN/LAN 端口映射 / 硬件流表 / 4in6 隧道** | `/usr/libexec/zx279133-wan-ports` | `/sys/kernel/debug/zx279133-wanid`（单文件，每行一个 WANID）<br>`/sys/kernel/debug/zx279133-flows*`<br>`/sys/kernel/debug/zx279133-tm`（单文件，含 `bppe_cnt/bppi_cnt`；末行 `se_ddr4` 是 4-Bulk DDR 状态）<br>`/sys/kernel/debug/zx279133-tm-drops`（RED/QMG/SSCH 丢包计数与 SSCH 每队列深度；不写任何配置或 selector 寄存器，`ssch_qlen` 会发 RED 间接读命令；`ssch_qlen` 是深度不是丢包数，`qmg_mon` 只看到 selector 复位值所选的队列，没有每队列丢包数）<br>`/sys/kernel/debug/zx279133-idm-punt`（IDM 上送直方图，`echo 1` 开启、`echo 0` 关闭）<br>`/sys/kernel/debug/zte-fnoffload-*/control` 写 `summary` 后在同一个 fd 上读出的 `geometry` 行（`ddr_ways`、`placement`）和计数行（`stat=已用/1024`，两种 SoC 相同；`zcam=已用/总数`，总数含给主机表保留的最后一个 cell）<br>`/sys/module/fnoffload/parameters/tun_4in6_pppoe`<br>`cat /proc/net/nf_flowtable_summary`、`cat /proc/net/nf_flowtable_hw`、`cat /proc/net/nf_flowtable_clients` |
| **Wi-Fi 6 (`mt76`) / Wi-Fi 7 (`ath12k`) 硬件卸载** | `iw dev`、`lspci` | `/sys/kernel/debug/zx279133_wifi`（单文件，含 `d15/d16/d17/d21/woe_present`）<br>`/sys/kernel/debug/zx279133_woe`（单文件，别名 `zte_woe`；MT7916 与 QCN9224 机型共用，内容随后端不同） |
| **NPU Smart SQM v5 / USCH 整形 / 单机限速** | `sqm-npu-ctl status`<br>`npu-qos status`<br>`zte-client-limits list` | `sqm-npu-ctl status` JSON（队列/计数器/`policy_gen`）；`zx279133-tm` 中的排队/BMU 计数 |
| **TUN 透明代理直通（Prism / Mihomo / Sing-box）** | `zwrt-ppu-selftest --quick`、`zx-sec-ctl` | `/sys/bus/platform/devices/*.ethernet/npu_tun`（`enabled` / `active` / `ppu_armed` 与 RX 分流计数） |
| **USB WAN 硬件卸载 & BTTL SEC 硬件加密** | `zx-sec-ctl`（如已安装） | `/sys/kernel/debug/zx279133-usb`（USB 机型单文件）<br>`grep zx279133 /proc/crypto` |
| **SR1010 双分区槽位查询与切换** | `zte-fwslot status` | `/proc/mtd` |

- **L2B 上送原因（`zx279133-l2br` 的 `punt[k]` 行）**：这是驱动侧的软件回放，不是 PPU 硬件计数，不占微码槽位。对 IDM 交给 CPU、属于已武装 L2B 桥的帧，驱动按微码的检查顺序，用自己写进 SDT 9 的主机行重放一次判断：`short`（不含 FCS 小于 60 B）、`sa_miss`、`sa_mask`（SMAC 行没有本桥的位）、`roam`（SMAC 行指向别的口）、`flood`（广播或组播）、`local`（目的是桥自身 MAC）、`da_miss`、`da_mask`、`hairpin`（目的行就是入口）、`other`（两行都命中，上送原因不在 L2B）。只计 VLAN 属于该桥的帧（PON 侧比对 `wire_vid`/`uni_vid` 或无标签，LAN 侧比对无标签口或 `lan_vid`）；同一口上其它 VLAN（路由 WAN、IPTV、管理）的上送帧只记入 `punt foreign`，不算原因。Wi-Fi WOE 直接上送的帧不计入。默认关闭（每计一帧要查两次主机表），开启：`echo 1 > /sys/module/npu/parameters/l2br_punt_stats`。
- **同口 LAN 路由回环（NAT loopback、单口多子网 / 多 VLAN）默认进硬件（自研，偏离原厂）**：从同一个有线 LAN 口进出的 LAN↔LAN 路由流（带不带 VLAN 都算，含 NAT loopback 的 SNAT+DNAT 双改写）由 `fnoffload.lan_hairpin`（默认 Y，旧名 `experimental_lan_hairpin` 保留为别名）下发硬件。原厂不这样做：原厂 switch.ko `chip_tm_init` 给每个有线口的 PORTOUT 置自身位，路由 HIT 路径经过 PORTOUT 检查（`PC 849 → 2634`，丢弃计入 `isolate_drop`），所以原厂硬件不做有线同口转发；ZWRT 的有线 SDT 6 行不置自身位，所以能放行。这条路径只在统一验收里实测，未经原厂验证。ZX201 伴随口 UNI 57（带 ZX201 伴随桥的机型上的 `lan1`，例如 AV5、G7715V5、G7615V2、G100S-17N3）也是有线口，同口路由和其它有线口一样跟 `lan_hairpin` 走：SDT 6 第 57 行不置自身位，帧走 NPU → ZX201 上联 → UNI 57，ZX201 不会从帧进来的口发回去（这是推理，要在台架 B5 确认）。始终留在软件、各有独立拒绝原因（`/proc/net/nf_flowtable_hw`）的情况：Wi-Fi 同 VAP 路由（`fnoffload: Wi-Fi same-VAP route kept in software (SDT 6)`，因为 Wi-Fi 行置了自身位，进硬件会被静默丢弃，所有机型都适用）；FTTR 主猫 UNI 56（`fttr0`）同口路由（`fnoffload: FTTR UNI 56 same-port route kept in software`，`zfp-fttr-hp` 分不清路由帧和桥接帧，例如从猫下的客户端访问从猫管理地址 `fttr0.4000`）；其它非有线口（`fnoffload: non-wired same-port route kept in software`）。`echo 0 > /sys/module/fnoffload/parameters/lan_hairpin` 让有线同口流全部回到软件（`fnoffload: lan_hairpin=0: same-port LAN route in software`），带 VLAN 的同口流也一样（例如同一个 LAN 口上两个 LAN 侧 VLAN 或子网之间的路由会改走 CPU）；只影响之后新下发的流，已在硬件里的流要等重新建连或 `conntrack -F`。NAT loopback 的两个方向都是上行、都做源地址改写（一个方向是 LAN IP，另一个是 WAN IP，源 MAC 都是 LAN MAC），所以最多占 16 个上行 WANID 中的 2 个；没有空闲 WANID 时这条流留在软件，原因是 `fnoffload: cannot allocate NPPT WAN profile`。非多口机型（`multi_port` 关）的有线同口行为不变。
- **带标签 LAN/PON 转 Wi-Fi（D-21 tagged）默认进硬件（照原厂）**：带标签的 LAN 成员 / 子接口或带标签 PON（例如 IPTV VLAN 桥）发往同桥无标签 Wi-Fi 的二层帧，在硬件里剥标签后交给 Wi-Fi（`npu.wifi_d21_tagged`，默认 Y）。依据是原厂 VLAN 表的剥标签动作（intel `864..876`、mtk `915..927`）之后端口号 ≥16 进 Wi-Fi 出口（`921 → 4842`）；剥标签时照原厂补上 r18[8] 修正（D-13 EG_UNTAG 模板 `PC 5464` 用原厂 `PC 2894` 的原字 `MOVI r18[8+:8]=14`）。新增 `zfp-l2b-tpid`（`zfp-l2b` 自己范围内的 `PC 5622..5627`）：带标签的 L2 桥接帧外层 TPID 不是 `0x8100` 就走 CPU；VID 0、QinQ、802.1ad 仍走 CPU。已知限制：VLAN 里的 PPPoE 帧空口 TID 固定落 BE。关闭：`echo 0 > /sys/module/npu/parameters/wifi_d21_tagged`；关闭后有带标签来源的网桥里 Wi-Fi 整个退出硬件槽，Wi-Fi → 带标签出口、同槽无标签 LAN ↔ Wi-Fi 也回到 CPU，只剩 1 个硬件口的网桥不再武装。`zx279133-l2br` 的 slot 行末尾 `wifi=` 是该槽的 Wi-Fi 口数。详见 [`docs/experimental-hooks.md`](docs/experimental-hooks.md#带标签-lanpon-转无标签-wi-finpuwifi_d21_tagged默认-y)。
- **FTTR mini-OLT 上行 DBA 默认用硬件 SR-DBA（照原厂）**：`zte_fttr.global.dba_mode` 默认 `hw`，由 ZX201 硬件按从猫的上报按需分配上行带宽（工作守恒），启动流程和 T-CONT 参数照原厂 G7615AV5 `xpondrv`（OMCC 44 B/map，数据 T-CONT 最大 1230 / 2460 Mb/s）；`static` 是以前的静态平分。`guaranteed_mbps` / `max_mbps` 只在 `hw` 下生效、对每台从猫一样，`0` 表示原厂值；`hw` 下 `t3_ranged` 上限 117。启动失败或没有从猫能发上行时自动退回 `static`，下次重启服务再试 `hw`（`start_guard` 要先保存一次 FTTR 设置或 `reload` 清掉启动守护），原因见 `ubus call zte.fttr status` 的 `dba_mode_active` / `dba_fallback_reason`（`bwmap_not_ready`、`start_guard`、`start_failed`、`no_grants`、`no_grants_provisional`、`sn_window_stuck`、`table_write_timeout`、`engine_stalled`），LuCI FTTR 配置页也会显示；单台从猫拔纤不会触发回退。两台以上已建立的从猫一起静默时马上回退，从猫不掉线，但这次回退是暂定的（`no_grants_provisional`），因为从猫也可能是一起断电（同一个插排、停电时只有主猫接了 UPS）或主猫光纤被拔（还没通过 LOID 认证等不参与判定的从猫在它们静默 3 s 以后还被听到时不回退）：回退后有从猫在 `static` 下被听到，就确认为 `no_grants`、保持 `static` 到下次重启服务；60 s 内没有从猫回来，就等到没有从猫在线、也没有从猫在注册时重新启用 `hw`（每次运行最多 3 次，`dba.rearms`）。所以拔主猫光纤、从猫一起断电不会再让主猫一直停在 `static`，除非从猫在这 60 s 内或 re-arm 还在等的时候回来（那时会被误确认为 `no_grants`）。新测距的从猫写表后听不到、同时没有别的从猫被听到时（已建立的从猫也静默也算，它们可能只是被拔了），每次注册记一次（`dba.fresh_strikes`），累计 3 次才回退，这种回退不是暂定的（单独一次也可能是那台从猫自己的接收问题）；只有一台从猫时，回退前它会反复掉线、断流（原生 1.244G 接收的 1.244G 从猫约 45 s，其余最长约 2 分钟），而它如果是自己持续收不通，第 3 次后同样会回退。手动回退：`ubus call zte.fttr action '{"cmd":"dba_static"}'`（到下次重启服务为止），或把 LuCI 的"DBA 模式"改成静态平分（保存会重启服务）。还没上台架，统一验收先做门槛 0（与原厂主猫逐项回读对比），详见 [`docs/experimental-hooks.md`](docs/experimental-hooks.md#fttr-mini-olt-硬件-dbadba_mode默认-hw)。
- **4-Bulk DDR 首次真正生效（未上机验证）**：以前 fnoffload 只在模块加载时（NPU 还没准备好）读一次布局，正常开机的板子实际跑的是单路 DDR、ZCAM 优先、4096 个 IKEY、1-bit RCLR 老化。现在第一条流时按 NPU 实际布局接管，所以 4-Bulk DDR 放置和 Bank0 age sweep 都是第一次真正启用，都还没在硬件上跑过。DDR 优先时所有流都装成 full 条目，不分配 IKEY；8192 个 IKEY 只在 `zcam_first=1` 时才第一次用到。
- **4-Bulk DDR 放置顺序**：`ZX279133` 默认 DDR 优先（`zcam_first=0`）；`echo 1 > /sys/module/fnoffload/parameters/zcam_first` 改为 ZCAM 优先，只影响新流。它只改放置顺序，4 路 DDR 和 age sweep 照样生效，IKEY 深度也按 NPU 实际值，不等于回到旧行为。`ZX279132` 固定 DDR 优先。4-Bulk 微码链装不上时降级为单路 DDR bulk 0 并打 warning，不再让 PPU 加载失败。NPU 布局变化而硬件里还有占位的流时，新流留在软件转发（`nf_flowtable_hw` 原因 `NPU layout change pending`），已在硬件里的流不变或只改 QoS 时照常原地更新；占位的流清空后自动换到新布局，删除失败而隔离的流每秒重试一轮（遇到第一次失败就停）。
- **硬件流计数与 ZCAM 保留**：`SDT 0x1d` FAST_STAT 在 `ZX279133` 和 `ZX279132` 上都是 1024 对（微码在所有 `SDT 0x1d` 处只取 10 位 stat_id，`ZX279132` 以前的 4096 对会回绕），fnoffload `summary` 里 `stat=已用/1024`。用满后新流照常进硬件，只是不带硬件计数（内核日志 `NPPT FAST_STAT groups exhausted (1024); offloading without HW counters`，老化靠硬件 age 表），不再退回软件反复重试。ZCAM 最后一个 cell（4 个 block × 256 = 1024 槽）留给主机表、组播、Wi-Fi 和 FTTR：这些表先用它，满了再用其余 cell；流（DDR 优先时的 Victim CAM 和 `zcam_first=1` 的 ZCAM 优先）只能用其余 cell。`summary` 里 `zcam=已用/总数` 的总数仍包含这 1024 个保留槽。
- **FTTR 伴随口 lan1 的队列**：FTTR 开启时，发往 lan1 的路由流不论有没有 SQM 优先级都放 Q0，和 `zfp-l2b` 桥接帧同一条按 RJ45 速率限速的队列（依据是微码解码，未上机验证），因此 FTTR 开启时 lan1（包括把它用作 WAN 的情况）没有 SQM 优先级区分。CPU 发往 lan1 的帧走 Q1，组播硬件路径用哪条队列未确认，这两类不和 Q0 合并限速。开启 qos_split 时规则不变：qos_split 把 Q0 从默认队列掩码里拿掉、留给 CPU 控制帧（ctrl_prio0），但 lan1 的 CPU 帧本来走 Q1，桥接帧不管 qos_split 都在 Q0。FTTR 关闭时端口整形就是 RJ45 速率，流恢复各自的 SQM 队列；哈希到 Q4（FTTR 队列）的流改放 Q3；如果当前默认队列掩码不含 Q3，改放掩码里其余最高的队列。开启 qos_split 时，掩码不含 Q0、严格优先队列、单独整形的队列，也不含权重和调度器里 Q4 权重不同的队列，所以 Q3 可能因为其中任一原因不在掩码里，流也不会改放到这些队列。掩码里只剩 Q4 时流留在 Q4：FTTR 关闭时 Q4 和这个口的其它队列一样按 RJ45 速率限速，只有 FTTR 开启时才是 2.2G 的 FTTR 队列。在有伴随 FTTR 口的板子上切换 FTTR 会自动重排已卸载的流。

### 3. 提交 Issue 必填信息与一键采集命令

提交 Issue 时请明确说明 **机型名称、固件版本、网络拓扑（如 XG-PON/10G-EPON 路由拨号或桥接、是否开启 SQM / Prism / Wi-Fi）与稳定复现步骤**，并在故障发生时复制执行以下一键采集命令将输出贴入代码块：

```bash
echo "=== 1. Release & Board ==="
cat /etc/os-release
echo "model=$(cat /tmp/sysinfo/model 2>/dev/null) board=$(cat /tmp/sysinfo/board_name 2>/dev/null)"
uname -a

echo "=== 2. ZFP 4-Zone Self-Test ==="
zwrt-ppu-selftest --all
zwrt-ppu-selftest --all --json

echo "=== 3. Kernel Alerts ==="
dmesg | grep -Ei 'zx27913|npu|ppu|pon|woe|fnoffload|warn|bug|oops|panic' | tail -n 80
```

> [!CAUTION]
> **隐私脱敏提醒**：公开发帖前请务必检查并打码您的 **光猫 SN、LOID / Password、PPPoE 宽带账号密码、公网 IPv4/IPv6 地址及设备真实 MAC 后三段**。`zte-onu-diag snapshot` 只打印现场文本快照（**不自动脱敏、不生成压缩包**），请先自行脱敏再粘贴；切勿在公开 Issue 中直接上传未脱敏的 `parameter tags` 或整机编程器固件备份。

---

## 新机型适配与 Pull Request 提交规范

欢迎社区开发者提交新机型适配、驱动修复与功能增强 PR！**在动手编写代码或发起 PR 前，请务必先完整阅读仓库内置标准规范文档：**

👉 **[`docs/new-device-and-pr-guide.md` — ZWRT（v4.0 / ZFP V4.0）新机型适配与 Pull Request 提交标准规范](docs/new-device-and-pr-guide.md)**

提交 PR 的核心要求摘要：
1. **对准 `next` 主线分支并采用通配准入与通用解耦范式**：构建系统已支持自动通配加载，新增社区机型允许直接增加纯源码设备树 `target/linux/zte/files/arch/arm64/boot/dts/zte/<soc>-<vendor>-<model>.dts` 与独立镜像文件 `target/linux/zte/image/boards/community/<vendor>_<model>.mk`；若同时需补充新外设支持或通用功能（如新 BOSA 校准、PHY / SerDes 参数、通用驱动或工具特性等），允许按通用抽象原则一并新增或扩展公共模块并建议分拆为独立 commit（**严禁把 `.dts` 写入内核补丁，严禁在 `02_network` / `01_leds` / C 驱动中硬编码单板特判，严禁继续使用已废弃的 `sg351-ge` 共用命名**）。
2. **严守原厂只读分区与首版安全引导红线**：必须基于真机 `cat /proc/mtd` 逐一核对并保护全部原厂引导与光/无线校准只读分区；尚未在真机完成闪存持久化与回退验证的机型，首版 PR 必须设置 `IMAGES :=` 仅生成 `initramfs.itb` 内存引导包。
3. **补丁 `100% 0-offset` 归口折叠、7 包解耦边界与 `ZFP` 指令槽「登记 · 注册 · 销毁」门禁**：修改 `patches-7.3/` 必须保证 `make target/linux/{clean,prepare} QUILT=` 零 offset / 零 fuzz，且既有驱动修复须归口折叠回宿主补丁（严禁无序堆叠 `7xx-fix-*` 碎片补丁）；用户态修改严守 7 个独立包职责分离；PPU 微码改动必须严格执行四分区 `ZFP` 指令槽 **前置登记、编译期断言与 `-ESTALE` 原子注册、失活逆序摘钩排空并刷回 `IDLE` 销毁** 闭环（非 13-bit `CBR` 直接目标严禁占用 `< 8192` 黄金槽）。
4. **随 PR 附上编译验证与实机 `zwrt-ppu-selftest` 报告**：按 [`docs/new-device-and-pr-guide.md`](docs/new-device-and-pr-guide.md) 第六节模板勾选核对清单并粘贴实机 `zwrt-ppu-selftest --all` / `--all --json` 输出。

---

## 致谢与许可

- 基于 [OpenWrt](https://openwrt.org/) 与 [ImmortalWrt](https://github.com/immortalwrt/immortalwrt) 构建。
- 遵循 GPL-2.0-only 及各软件包对应开源许可证。
