# 默认关闭的实验性口子（只展示接口，不实际使用）

本文列出 ZWRT-Mod 里所有"留了口子、默认不启用"的自研硬件路径。

规则（用户 2026-12-19 定）：原厂固件里没有对应硬件路径的自研功能，代码照常编译进固件，但默认不武装：

- 不手动打开就不生效；
- 关闭时不往 PPU 写任何东西；
- 槽位照样登记保留，以后有人要用可以自己接着做。

这些口子都**没有上台架验证**。验收只检查一件事：**关闭状态下没有任何效果**（PPU 镜像、流表行为、计数都和没有这个补丁时一样）。验收时不会打开它们。

下文的开关都是内核模块参数，没有 uci 选项，也没有 LuCI 界面。用 `echo` 写 sysfs 只在本次开机有效，重启后回到默认值。

## 一览

| 口子 | 补丁 | 开关（默认值） | PPU 槽位 | 状态 |
|---|---|---|---|---|
| 路由组播硬件复制 `zfp-mcast-route` | 751 | `npu.mcast_route_hw`（0） | Zone E2A `11360..11383`；OEM `PC 1662`、`1837` 挂钩，`PC 1714` 改 clr=1 | 未实机验证，默认不启用，仅展示接口 |
| 6in4 / 6rd 双向硬件转发 `zfp-6in4` | 762 + 763 | `nf_flow_table.hw_6in4`（N）+ `fnoffload.tun_6in4_offload`（N） | Zone E2A `11448..11539`（登记 `11448..11575`）；挂钩 `PC 42`、`591`、`288`、`5718` | 未实机验证，默认不启用，仅展示接口 |
| USB WAN 经 vport 47 直出 | 771 | `npu.usb_wan_egress`（`loop`） | `zfp-usb` Zone E2A `11136..11163`、Disp1936 `PC 5317` 槽；vport 47 保留 | 未实机验证，默认不启用，仅展示接口 |
| 带标签入口转无标签 Wi-Fi（D-21 tagged） | 780 | `npu.wifi_d21_tagged`（N） | 无新槽位：只改 `zfp-l2b-wifi` 第 10 字（`PC 11110`） | 未实机验证，默认不启用，仅展示接口 |
| 隔离 Wi-Fi VAP 留在硬件桥（D-21 isolated） | 783 | `npu.wifi_d21_isolated`（N） | Zone E2A `11608..11627`（登记 `11608..11671`）；改 `zfp-l2b-wifi` 第 11 字（`PC 11111`） | 未实机验证，默认不启用，仅展示接口 |
| 同口 LAN↔LAN 路由回环（NAT loopback） | 746 | `fnoffload.experimental_lan_hairpin`（N） | 无 | 未实机验证，默认不启用，仅展示接口 |
| mini-OLT 工作守恒 DBA（G12） | 无（只有设计方向） | 无 | 无 | 未实现，无代码 |

## 751 `zfp-mcast-route`：路由组播硬件复制

- **做什么**：对 ipmr 默认表里的路由组播（例如 `zte-iptv-omcproxy` 建的 MFC），用 740/750 的原生组播复制在 PPU 里转发。每个副本都做单播快转对路由帧做的事：SMAC 换成路由器 MAC，IPv4 TTL 减 1，更新头校验和。这几条指令照抄单播快转的 OEM `PC 187/188`、`235..242`。TTL ≤ 1 的副本走 OEM 例外出口 `PC 4226`。
- **为什么只是口子**：原厂没有路由组播卸载。原厂 `igmp_proxy` / `mld_proxy` 只用软件 MFC；原厂各 `.ko` 都不碰 ipmr；原厂组播出口 ACL 改不了 SMAC 和 TTL。这是自研路径，没有上台架验证。默认情况下路由组播留在 CPU。
- **开 / 关**：
  - 开：`echo 1 > /sys/module/npu/parameters/mcast_route_hw`
  - 关：`echo 0 > /sys/module/npu/parameters/mcast_route_hw`。最后一个路由组移除后摘钩；PPU 重载时也会清掉。
  - 查看：debugfs `mcast` 里的 `route=`、`hooked=`、`events=`、`skipped_route=`，路由组会单独标出。
- **PPU 槽位**：Zone E2A `11360..11383`，在组播块 `11352..11383` 里面。其它模块不得再改 OEM 块 `1660..1663`、`1712..1715`、`1836..1839`。
- **打开后写什么**：
  - 先写 `11360..11383` 的程序，路由器 MAC 作为立即数写在程序里；
  - 确认 `PC 1662`、`1714`、`1837` 还是 OEM 原字之后，把 `1662`、`1837` 改成跳到程序，`1714` 改成 clr=1；
  - 硬件组的成员字带 bit 31（SDT `0x03`），标记"这个副本要做路由改写"；
  - 注册 ipmr FIB notifier；已进硬件的 MFC 置 `MFC_OFFLOAD`，每 2 s 刷新 lastuse 和包计数，防止 `zte-iptv-omcproxy` 的 300 s 空闲检查误删。
  - 为 0 时 notifier 都不注册，PPU 里什么都不写。
- **已知限制**：
  - 只做 IPv4；ip6mr 路由留在 CPU。
  - 入口 VIF 必须是 WAN/PON 网卡，而且不是网桥成员；所有出口 VIF 的 TTL 阈值为 1，并且 MAC 相同。PPU 只放得下一个路由器 MAC，从别的 MAC 出去的路由留在 CPU。
  - 出口网桥要开 snooping 并且有 querier；本机加入、源过滤的组不做。
  - 入口接口上还有第二个本地监听者（msd、udpxy）时，这条路由留在 CPU。
- **状态**：未实机验证，默认不启用，仅展示接口。

## 762 / 763 `zfp-6in4`：6in4 / 6rd（sit）双向硬件转发

- **做什么**：
  - 762 让 `nf_flow_table` 把经过 sit 网卡的流交给硬件驱动：封装方向带 IPv4 `TUNNEL_ENCAP`，解封装方向带外层端点的 `ENC_IPV4_ADDRS` 精确匹配键。
  - 763 让 fnoffload 接收这两类规则，并按需装载 `zfp-6in4` PPU 程序。
  - 入口：认 protocol 41、IHL 5、不分片、已武装的外层端点，跳过外层头后进原厂内层 IPv6 路径 `PC 2920`（查表；未命中经例外 `0x54` 上送 CPU）。
  - 出口：WANID 4in6 模式 3，借用原厂 4in6 插头序列（`3080..3094`）腾出 20 字节，写入外层 IPv4 模板和目的地址，用原厂 VXLAN-WAN 封装的增量校验和指令（`3730..3738`）补 tot_len 和头校验和。
- **为什么只是口子**：原厂微码不查 6RD 表、不比较 IP proto 41，原厂驱动也不写这些表，所以原厂没有 6in4 / IPIP 硬件卸载（评估见 [`tunnel-and-cpu-paths.md`](tunnel-and-cpu-paths.md#原厂隧道硬件卸载评估g262026-12-19)）。按规则这类隧道只走软件快转。双向代码已经写好，保留成默认关闭的口子，没有上台架验证。
- **开 / 关**：两个参数都置 1 才启用，任一为 0 就不下发：
  - 开：
    `echo 1 > /sys/module/nf_flow_table/parameters/hw_6in4`
    `echo 1 > /sys/module/fnoffload/parameters/tun_6in4_offload`
  - 关：把任一参数写回 0。之后不再接收新的 6in4 规则；已经在硬件里的 6in4 规则要等对应的流删除，最后一条删除时摘钩，范围回到 IDLE。
  - 查看：fnoffload CTL 摘要里的 `tun6in4 enc_flows= dec_flows= enc_pkts= dec_pkts= armed= users= arms= disarms= refused_stale= refused_busy= hook_lost=` 一行，以及 `/proc/net/nf_flowtable_hw` 里的拒绝原因。
- **PPU 槽位**：程序在 Zone E2A `11448..11539`，登记范围 `11448..11575`，`11540..11575` 保留。挂钩点 `PC 42`、`591`、`288`、`5718`。
- **打开后写什么**：第一条 6in4 规则下发时，先把每个挂钩点、以及程序要复制或跳入的每个原厂字和原厂镜像比对，任何一处不同就拒绝（计 `refused_stale`）；比对通过才写 `11448..11539` 并挂钩。另外写这条隧道的 WANID（SDT `0x02`，模式 3）、SDT `0x14` 外层 IPv4 模板（含预算好的头校验和）和 SDT `0x15` 目的地址，以及流表项。关闭时每条 6in4 规则在写表之前就被拒绝，挂钩点保持原厂字，范围保持 IDLE。
- **已知限制**：
  - 同一时间只支持一条隧道（第二条计 `refused_busy`）。
  - PPPoE WAN 和带 VLAN 的 WAN 不卸载：程序没有 PPPoE 分支，只剥 14 字节二层头。
  - 内核的硬件流是双向的（`NF_FLOW_HW_BIDIRECTIONAL`），任一方向下发失败，整条流都留在软件。
  - **PC 2958 检查**：4-Bulk DDR Miss-Chain 会改写 `PC 2958` 的未命中目标。763 对这个字同时接受原厂字和 DDR 链改写后的字（按芯片现算，并用 `static_assert` 钉在 741 的值上），所以 DDR 链装载时也能武装。分析和实现见 [`tunnel-and-cpu-paths.md` 的"6in4 与 PC 2958"一节](tunnel-and-cpu-paths.md#6in4-与-pc-2958)。打开时要补测：表项落在 DDR bulk 里的解封装流应计为硬件命中，而不是上送 CPU。
  - 微码复位（`mcode_restore`）整块写回 block 588 时会连带抹掉 `PC 591` 的挂钩。763 在已武装状态下每次下发新规则时检查全部四个挂钩点（`42`、`591`、`288`、`5718`），任何一处丢了就计 `hook_lost`、摘掉剩下的挂钩，再重新比对、武装。两次下发之间挂钩丢失的那段时间，6in4 帧走原厂路径（上送 CPU）。正常拆除路径会先清空流表（先摘钩），下次准备时全量重载。
- **状态**：未实机验证，默认不启用，仅展示接口。

## 771：USB WAN 经 vport 47 直出

- **做什么**：USB WAN 出方向（LAN → USB）原来走 SMAC0，进内部 GE PHY 10 环回，由端口 0 的 SSCH 整形，速率封顶约 940 Mbit/s。GE 口占着 SMAC0 的板子（例如 G100P 的 lan5）原来整个 USB 卸载都跳过，USB WAN 走 CPU。直出模式让流以 vport 47 为出口，像 Wi-Fi WAN vport 那样由 `zfp-wifi-tx` 打 `WF` 标记后经 IDM 交给 USB 网卡。WOE 占着 `PC 4842` 时，PPU 会把它当 Wi-Fi TX 未命中（trap `0x64`）上送，驱动同样接住。
- **为什么只是口子**：原厂固件没有 USB WAN；直出路径没有上台架验证。用户决定"不需要 USB 接网卡，留着、注释掉、留个口子"。
- **开 / 关**：`/sys/module/npu/parameters/usb_wan_egress` 取以下四个值之一：
  - `loop`（默认）：SMAC0 空闲的板子走 SMAC0 环回，和加这个补丁之前一样；其余板子 USB WAN 走 CPU；
  - `auto`：SMAC0 空闲时环回，否则直出；
  - `direct`：直出（实验）；
  - `off`：USB WAN 一律走 CPU。
  - 开：`echo direct > /sys/module/npu/parameters/usb_wan_egress`；关：`echo loop > /sys/module/npu/parameters/usb_wan_egress`。
  - 查看：debugfs `zx279133-usb` 里的 `egress=`、`mode=`、`direct_active=`、`smac0_free=`、`d22_loaded=`、`direct_wf_pkts=`、`direct_trap_pkts=`。
- **PPU 槽位**：`zfp-usb` Zone E2A `11136..11163`（D22 程序，没有空闲 SMAC0 的板子只跑入口那一半 `11148..11163`），Disp1936 的 `PC 5317` 槽改为 USB CBR；vport 47 保留给 USB WAN。没有新增 E2A 槽位。
- **打开后写什么**：USB WAN 流的硬件表项以 vport 47 为出口；`zfp-usb` 程序和 `PC 5317` 槽见上。
- **已知限制**：
  - 直出没有环回，也就没有 940 Mbit/s 上限，但也没有端口 0 的硬件整形，改由 USB 网卡的软件 qdisc 管速率。
  - **关闭时是否写 PPU**：D22 程序的装载条件是 `zx279133_usb_ppu_wanted()`：板子支持 USB 卸载，并且 SMAC0 空闲（和加这个补丁之前一样）或模式为 `auto` / `direct`。所以没有空闲 SMAC0 的板子（G100P）在默认 `loop`（以及 `off`）下不写 `11136..11163`，也不改 `PC 5317` 槽，PPU 镜像和不打这个补丁时一样。
  - 这类板子上运行时改成 `auto` / `direct`，要到下次微码装载才生效（或者作为模块参数在加载时传入）；在那之前 USB WAN 仍走 CPU。运行时从 `direct` 切回 `loop`，已经写进去的 D22 字留到下次装载。
- **状态**：未实机验证，默认不启用，仅展示接口。

## 780 `wifi_d21_tagged`：带标签入口转无标签 Wi-Fi

- **做什么**：D-21（`zfp-l2b-wifi`，Zone E2A `11100..11115`）第 10 字原来是 `CBR 1591 if r2[4]`：带标签入口的二层帧一律上送 CPU。打开后这个字改成 NOP，带标签入口的帧在硬件里转给无标签的 Wi-Fi 端口。前提是 D-13 v2 的 EG_UNTAG（`5461..5468`）已经剥掉标签并修正了 r20 的长度和头偏移，Wi-Fi 出口在 `4873` 按 r20[16] 重算 r6，和有线出口在 `924` 的做法一样。
- **为什么只是口子**：自研路径，原厂里没找到对应做法，没有上台架验证。默认带标签入口仍走 CPU。
- **开 / 关**：`echo 1 > /sys/module/npu/parameters/wifi_d21_tagged` 打开，写 0 关闭。写参数会触发一次 l2br 同步，重建 D-21。查看：debugfs `zx279133_wifi` 的 `policy:` 行里的 `d21_tagged=`。
- **PPU 槽位**：没有新槽位，只改 `zfp-l2b-wifi` 第 10 字（`PC 11110`）。
- **打开后写什么**：只有当某个网桥既有 Wi-Fi 端口、又有带标签的来源（带标签的 LAN 成员或子接口、带标签的 PON）时才把第 10 字写成 NOP；否则保留原字。所以没有 VLAN 的配置即使打开，PPU 镜像也不变。
- **已知限制**：依赖 D-13 v2 EG_UNTAG 已经剥标签；其它情况没有核对。
- **状态**：未实机验证，默认不启用，仅展示接口。

## 783 `zfp-l2b-wifi-iso`：隔离 Wi-Fi VAP 留在硬件桥

- **做什么**：同一个网桥里有两个及以上 `isolate 1`（`BR_ISOLATED`）的 MT7916 WOE VAP 时，让它们留在硬件二层桥里。`zfp-l2b-wifi` 第 11 字从 `JMP 4842` 改成跳到 `11608`，在那里按原厂 `PC 4737..4741` / `4864..4868` 的写法查 SDT `0x65` 的源、目的 VAP：两边都带隔离位 r36[24] 就在 PPU 里丢弃（`4256`），查不到上送 CPU，其余回到 `4842`。
- **为什么只是口子**：原厂把隔离站点的 Wi-Fi 入口交给 CPU（`PC 4745 → 4774 → trap 0x21`，WorkMode 3 除外）。这是自研路径，没有上台架验证。默认隔离 VAP 不进硬件二层桥。
- **开 / 关**：`echo 1 > /sys/module/npu/parameters/wifi_d21_isolated` 打开，写 0 关闭。写参数会触发 l2br 重新发现。查看：debugfs `zx279133_wifi` 的 policy 行里的 `d21_isolated` 和 `iso_drop_hw`。
- **PPU 槽位**：Zone E2A `11608..11627`，登记 `11608..11671`（`11628..11671` 保留）；另改 `zfp-l2b-wifi` 第 11 字（`PC 11111`）。
- **打开后写什么**：l2br 发现、端口解析和学习路径都会接纳隔离的 MT7916 WOE VAP（动态 vport 16..46，不含 Mesh 回程），每个槽位统计自己的隔离 VAP 数；同桥有两个及以上隔离 VAP 时写 `11608..11627` 并改第 11 字。摘钩时每次重编程都先恢复 `PC 607`，第 11 字先回到 `JMP 4842` 再清块；只有写过才清，微码重载会清掉状态。关闭时 `11608..11627` 从不写入，驱动和 PPU 镜像与没有这个补丁时一样。
- **已知限制**：
  - 只对 MT7916 WOE VAP 有效（AV5），其它隔离端口仍不进硬件桥。
  - 同 VAP 流量仍被 `zfp-l2b` 的同口检查上送；泛洪和未知 DA 仍走 CPU。所以隔离↔隔离在硬件里永远不会转发。
- **状态**：未实机验证，默认不启用，仅展示接口。

## 746 `experimental_lan_hairpin`：同口 LAN↔LAN 路由回环

- **做什么**：从同一个 LAN 口进出、入口无标签且规则不 push VLAN 的 LAN↔LAN 路由流（NAT loopback，或一个口上的两个子网），默认留在软件，`/proc/net/nf_flowtable_hw` 里记一个专门的拒绝原因。打开后这类流也下发硬件。入口带标签或规则 push VLAN 的同口流本来就会下发，不受这个参数影响。例外是 FTTR 的 UNI 56（`fttr0`）：入口和出口都是 UNI 56 的路由流一律留在软件，不看标签和 push，这个参数也打不开（见下面的限制）。
- **为什么只是口子**：硬件能不能把帧从入口原路送回去没有证实；`zfp-l2b` 桥接路径本来就特意把 `in_port == da_port` 上送 CPU。没有上台架验证。
- **开 / 关**：`echo 1 > /sys/module/fnoffload/parameters/experimental_lan_hairpin` 打开，写 0 关闭（只影响之后新下发的流）。
- **PPU 槽位**：无。
- **打开后写什么**：不改 PPU 程序，只是让这类流的表项进硬件流表。
- **已知限制**：FTTR 主猫上，`zfp-fttr-hp` 的反射丢弃（以及开了从猫隔离时的 56→56 丢弃）分不清路由帧和桥接帧。所以 755 的 `zx279133_flow_parse()` 把入口和出口都是 UNI 56 的路由流一律留在 CPU（例如从猫 A 下的客户端访问从猫 A 的管理地址、从猫之间的跨子网路由），`experimental_lan_hairpin` 对它们不起作用。这个参数只影响其它 LAN 口。
- **状态**：未实机验证，默认不启用，仅展示接口。

## 755 / G12：mini-OLT 工作守恒 DBA（只有设计方向）

- **做什么**：FTTR 主猫 mini-OLT 的上行 DBA 现在是静态均分：N 台从猫时每台大约分到总上行的 1/N，空闲带宽不能借给忙的从猫；`guaranteed_mbps` / `max_mbps` 也没有用上。设计方向是把 `zte-fttrd` `zx201_olt.c` 的 `zx201_dba_rebuild_steady_map` 改成工作守恒 DBA，先确认原厂用哪种 DBA 模式，再统一默认值。
- **为什么只是口子**：原厂用哪种 DBA 模式还没有确认；本轮没有实现。
- **开 / 关**：无。树里没有代码、没有参数，也没有设计文档。
- **PPU 槽位**：无。DBA 在 ZX201 的 DBA 寄存器里，不占 PPU。
- **打开后写什么**：无。
- **已知限制**：`max_mbps` 维持原厂值（1230 / 2460），不变。
- **状态**：未实现，无代码。

## 看过但不算口子的默认关闭开关

下面这些开关默认也是关闭（或者只在特定配置下打开），但不属于"原厂没有、留口子"这一类，列在这里，方便核对"全部"是否列全。

| 开关 | 补丁 / 来源 | 为什么不算口子 |
|---|---|---|
| `fnoffload.experimental_nat66`、`fnoffload.experimental_police`、`fnoffload.experimental_mac_limits`、`npu.experimental_sqm` | 380 / 360（本轮之前已有） | 本轮之前就有的可选功能，模块参数默认 N。SQM 和客户端限速由 `sqm-npu-policy`、`zte-core` 在用户启用功能时经 NPU ioctl 打开对应的标志（`ZTE_NPU_QOS_F_SQM_ENABLED`、`ZTE_NPU_QOS_F_MAC_LIMIT_ENABLED`）；`experimental_nat66`、`experimental_police` 没有软件包去设。不是本轮的口子 |
| `npu.tun_classify`（`zfp-tun-class`，Zone E2B `11868..11879`） | 737（本轮之前已有） | 本轮之前就有的 TUN 旁路预分类，权限 0444，只能在加载时设置，默认关闭；不是本轮的口子 |
| `police_burst_unit`、`experimental_vid_key`、`experimental_vlan`、`experimental_4in6_pppoe` | 380 / 340 / 737 | 一个是限速令牌单位的取值参数，其余是旧名字的兼容别名，不是独立功能 |
| `fnoffload.zcam_first` | 746 | 4-Bulk 放置顺序（ZCAM 先 / DDR 先）的 A/B 开关，用于验收对比，不是新硬件路径 |
| `npu.l2br_punt_stats` | 746 | L2B 上送原因计数，纯驱动侧诊断，不占 PPU 槽位 |
| `npu.wifi_hairpin_cpu` | 780 | 默认 N 就是原厂行为（同 VAP 单播硬件转发）；置 Y 是退回 CPU 的兜底 |
| `npu.mcast_fttr` | 740 | 由 `zte-fttrd` 按 FTTR 状态写入，不是手动口子 |
| `npu.mcast_cpu_copy` | 750 | 默认 1（用户决定"开着去验收"），自研但默认开启 |
| `nf_flow_table.tun_fastpath`、`fnoffload.tunnel_sw_members`、firewall4 `flow_offloading_tunnels` | 760 / 761 / fw4 007 | 默认开启；隧道网卡作为 flowtable 纯软件成员，不是硬件路径 |
| mt76 `zte_napi_threaded` | mt76 201 | 默认 0；RX NAPI 线程化的性能选项，不是硬件路径 |

另外，下面这些自研功能经用户决定**默认开启**，不在本文范围，说明见 [README](../README.md)：

- FTTR mini-OLT 一组：反射保护、配置了才生效的从猫隔离、Q5 优先队列（`fttr_prio=2`）、OMCI 走 Q7、CPU 帧分类；
- 组播：snooping、querier 门控、mrouter 不阻塞、mcgem 按 DA 分流、CPU 副本投递；
- WOE 重排序自动回到硬件和看门狗；
- 有线 G19 / G22 / G23；
- FTTR FDB 1024。
