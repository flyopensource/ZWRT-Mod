# 隧道与 CPU 路径：哪些在 NPU 硬件里，哪些不在

本文记录 ZX279133 / ZX279132 NPU 对各类隧道和"本质 CPU"路径的硬件能力（来自原厂 `np.ko`、`plat_132.ko`、
`mcode_intel.bin` 与 AV5 原厂 `mcode_mtk.bin` 的逆向），以及 ZWRT-Mod 在没有硬件可用时做的优化。

## 一览

| 路径 | NPU 硬件 | ZWRT-Mod 现状 |
|---|---|---|
| DS-Lite / 4in6 | 有（原厂双向：微码 + `dslite_*_table_set`） | 硬件转发（`zfp-tnl`） |
| 6in4 / 6rd / IPIP / GREv0（路由器终结） | 无：原厂微码不查 6RD/GRE 表、不比较 proto 41/4，原厂驱动不写这些表（见"原厂隧道硬件卸载评估"） | 软件 `nf_flow_table` 两段式快转（319）+ `zfp-tnl-rss` 分核；按规则不做硬件 |
| WireGuard（`wg0`） | 无（ChaCha20 在 CPU） | 隧道网卡作为 flowtable 纯软件成员，双向走软件快转（319/736/737/741 + fw4 007） |
| IPsec xfrm 接口 | 加解密可走 BTTL SEC；转发无 | 同上，xfrm/vti 进 flowtable 软件快转 |
| OpenVPN（`tun` / DCO `ovpn`）、用户态 TUN 代理 | 无 | 同上；`ovpn` 保持 NEIGH 发送（多 peer 需要路由 nexthop） |
| VXLAN | 原厂有 VXLAN-WAN 上行封装（PC 3714..3851）；下行未核实 | 软件快转（vxlan 网卡进 flowtable） |
| EoGRE（gretap，GRE 0x6558） | 只有 `mcode_intel` 有，两个方向都有（解封装 PC 2838..2976，封装 2991..3046）；AV5 / G1615 原厂微码里没有，G100P 原厂微码未评估 | 软件快转（gretap 进 flowtable） |
| L2TP / PPTP 客户端 | 微码有双向代码，但原厂驱动从不写封装模板表（SDT 0x2a），原厂上行不在硬件；下行未核实 | CPU（PPP 路径） |
| GRE / 裸 ESP 穿透（不终结） | 无：快速键只有 TCP/UDP，其它协议在异常计数表里记为上送 | CPU（NAT-T IPsec 是 UDP，已硬件卸载） |
| 本机终结流量（iperf3、Samba、LuCI） | IDM 发送描述符只有单缓冲 | 软件 GSO（见下） |

## 隧道网卡作为纯软件 flowtable 成员

`nf_flow_table` 只有在流的最终出口设备是 flowtable 成员时才建快转（软件和硬件都是）。以前 `wg0`、xfrm、
`tun`、`ovpn`、`vxlan0` 永远进不了成员表：硬件模式下 fw4 对每个设备做 `flags offload` 试探，fnoffload 的
间接块回调拒绝所有非 NPU vport；软件模式下 fw4 补丁 005 按名字排除；319 又按 kind 排除了 `tun`。
所以这些流每个包都要走完整 netfilter。

这部分现在用上游的实现（fxfall/ZWRT 14f245b501 / 2fcd4bdb1d，由我们的 #382 改写），分在 319 / 736 / 737 / 741 和 firewall4 007 里，ZWRT-Mod 原来的 760 / 761 已删除：

- 319：`tun` 排除改为 `nf_flow_table.tun_fastpath`，**默认 N**：用户态 `/dev/net/tun` 网卡（ZeroTier、EasyTier、
  Tailscale、TUN 模式代理、OpenVPN tun）默认仍走完整转发路径，要快转需手动置 1；`ovpn` 保持 NEIGH 发送。
- 736：硬件规则失败时保留带 extack 文本的拒绝原因；xfrm 和 `IFF_NOARP` 的 NEIGH 设备（xfrm / ovpn / vti）
  直接返回 `-EOPNOTSUPP`，每条流只记一次“不支持”，不反复重试。
- 737 / 741：fnoffload 在端口和 iflink 解析里无条件拒绝隧道类 kind；只对 `TC_SETUP_FT` 把 wireguard / xfrm /
  ovpn / vti / sit / ipip / gre / gretap / erspan / ip6tnl / ip6gre / vxlan / geneve 等内核隧道网卡绑定为
  `sw_member`（回调立刻返回 `-EOPNOTSUPP`，不计入“最后一个 NPU 设备离开时清空硬件表”）。模块参数
  `fnoffload.tunnel_sw_members`（默认 Y）；`tun` 另由 `fnoffload.tun_sw_members` 控制（**默认 N**）。
  CTL 摘要多一行 `members npu=N sw=M tunnel_sw_members=1 tun_sw_members=0` 和每个 `sw_member dev=...`。
- firewall4 `007`：新默认选项 `firewall.@defaults[0].flow_offloading_tunnels`（默认 1），内核隧道网卡进 flowtable；
  用户态 `/dev/net/tun` 网卡（tun* / tap* / zt*）始终不加入。
  设为 0 恢复旧行为。

注意：这是 CPU 上的软件快转，省掉的是 netfilter 逐包遍历，不是硬件转发。WireGuard / OpenVPN 的加解密
本来就在 CPU（G30 "本质 CPU"）。

安全上要知道的（与其他 flowtable 成员相同，不是隧道特有）：

- 一条流在 forward 链里被接受并卸载后，后续包不再经过 forward 规则。之后改防火墙规则、
  zone 或策略路由，对已经卸载的流要等它在 flowtable 里超时（或连接重建）才生效；
  要立刻生效可以 `fw4 reload`（重建 flowtable），装了 conntrack 工具时也可以 `conntrack -F`。
- 只有 forward 链接受的流才会进 flowtable，第一个包照常过完整规则；input / output 不受影响。
- IPsec（xfrm）解密后的包带 sec_path，内核不会把它们放进 flowtable，策略检查照常。
- 不想让隧道流量走快转：`uci set firewall.@defaults[0].flow_offloading_tunnels=0`，
  `uci commit firewall`，`fw4 reload`。

## 为什么不给 LAN 网卡开 `NETIF_F_SG`（G29）

- IDM 发送描述符（`struct zx279133_idm_desc`）只有一个 32 位缓冲地址和长度，没有链式字段。
- 原厂 `plat_132.ko` 的 `idm_cpu_tx` 只映射一个缓冲；`net_tcp_gso_tx` 为每个分段新分配一个 nbuf，
  拷贝头和负载后软件算校验和（`net_gso_checksum_upload`）。原厂也没有多缓冲发送。
- Linux 不开 SG 时走软件 GSO 生成线性分段，每段一次拷贝，与原厂一致。开 SG 再在 xmit 里 `skb_linearize`
  没有收益，所以维持现状。

## 原厂隧道硬件卸载评估（G26，2026-12-19）

规则（用户 2026-12-19 定）：原厂固件不在 NPU 硬件里卸载的隧道类型，ZWRT-Mod 也不做，只走软件快转
（上文的 flowtable 纯软件成员）。之前写好的 6in4 双向硬件代码（762/763，`zfp-6in4`）作为默认关闭的
实验性入口保留：`nf_flow_table.hw_6in4=0`、`fnoffload.tun_6in4_offload=0` 时不装载、不改 PPU，6in4 流
与没有这两个补丁时一样走软件快转；两个参数都置 1 才启用，未经实机验证。Zone E2A `11448..11575` 继续登记给它
（程序占 `11448..11551`，`11552..11575` 保留）。763 对 `PC 2958` 同时接受原厂字和 4-Bulk DDR 链改写后的字，
DDR 链装载时也能启用，见下面"6in4 与 PC 2958"一节。所有默认关闭的口子汇总在 [`experimental-hooks.md`](experimental-hooks.md)。

### 6in4 与 PC 2958

本节是隧道 lane 读 763 与 741 源码得出的分析，修法已在 763 里实现（集成修复轮，2026-12-20）；都没有在设备上运行过。

**763 为什么要检查 PC 2958**：2958 不是 6in4 的挂钩点。6in4 解封装后跳进原厂内层 IPv6 路径 `PC 2920`，
`2949` 做内层 IPv6 查表，2958 是查表之后的原厂分支：

- 命中：继续执行 `2959`；
- 未命中：跳到 `2979`（例外 `0x54`，上送 CPU）。

763 武装前把 2958 列在原厂字清单里（`0x010805c785d1cbe0`），只是为了确认这个分支还是原厂的样子。

**741 对它做了什么**：4-Bulk DDR Miss-Chain 只改写未命中的目标，改成跳到 DDR 链桩 `chain_pc + 2*8`。
这个桩在 SDT `0x47` / `0x48` / `0x49` 里用同一个键再查一遍：

- 命中：继续执行 `2959`；
- 最后一路也未命中：跳到 `2979`。

所以 DDR 链只是多查了几路，6in4 依赖的 `2959`（命中）和 `2979`（未命中上送）两个落点都没变；
放在 DDR 表里的 6in4 流也能在硬件里查到。6in4 自己从不写 2958，741 在 6in4 武装期间把它恢复成原厂字也没有影响。
741 的代码（`9324..9355`）和 6in4 的范围（`11448..11575`）不重叠。

**原来的影响**：4-Bulk DDR 链在 ZX279133（AV5、G100P）上默认装载，装载后 2958 不再是原厂字。763 原来只认原厂字，
6in4 每次武装都会以 `-ESTALE` 被拒（`refused_stale` 递增），即使两个参数都置 1 也上不了硬件。

**现在的做法（763）**：2958 从原厂字清单 `zfp_6in4_stock[]` 里拿掉，`zfp_6in4_check_locked()` 单独检查它，接受两种字之一：

- 原厂字 `ZFP_6IN4_PC2958_STOCK` = `0x010805c785d1cbe0`；
- DDR 链改写后的字，按当前芯片现算：
  `ZFP_6IN4_BR(zx279133_ppu_ddr4_chain_pc(eth) + 2*ZX279132_PPU_DDR4_CHAIN_STRIDE, 2959, 0x4be0)`。

不管 `ppu_ddr4_chain_active` 是什么状态，两种字都接受，也不在武装时存下当时的值再比。
763 没有直接调用 741 的 `zx279132_ppu_miss_br_insn()`：它在 np.c 里是 static，导出会让后续补丁的 np.c hunk 产生 offset。
所以 763 用自己的 BR 编码，再用 `static_assert` 把结果钉在 741 的值上：原厂字 `0x010805c785d1cbe0`、
ZX279133 链字 `0x010805c7923e4be0`（未命中目标 `9340`）、ZX279132 链字 `0x010805c799024be0`，与上面手算的一致。
以后 741 挪动 DDR 链位置时，这几条断言会编译失败，需要重新核对。

**台架补测（只在有人打开 6in4 时）**：一条表项落在 DDR bulk 里的 6in4 解封装流，应该计为硬件命中，而不是上送 CPU。

### 材料与方法
- 原厂驱动：三份 `np.ko`——G7615AV5 原厂 V3.0.6P3N3、G1615 原厂 V3.0.6P4N2，以及另一会话从
  G100P 机器上取出的那份（该机 `/etc/version` 为 2025-06-24 的 ZTE 原厂 rootfs）。
- 原厂微码：AV5 原厂 `mcode_mtk.bin` 两个版本（V3.0.6P3N3 与另一版本）、G1615 原厂 `mcode_mtk.bin`，
  三份的隧道代码完全一致（下表 `mcode_mtk` 列的 PC 对三份都成立）；ZWRT-Mod 在各机型加载的
  `mcode_intel.bin`（v0x10001.0x1），它不是这三台机器的原厂微码。G100P 原厂用的是
  `/etc/mcode_133/mcode_mtk7992.bin`，本地没有这份文件，**未评估**。
- SDT 表号：`np.ko` `.rodata` 里按 SDT 号排列的名字指针表（偏移 0xb9c0）。与驱动已知值吻合：
  `DSLITE_SIP` 0x14、`DSLITE_DIP` 0x15、`DSLITE_HL` 0x19。其余隧道表：`VXLAN_MAC/IP/UDP/ID` 0x0f..0x12、
  `6RD` 0x16、`GRE` 0x18、`6RD_ID` 0x26、`L2TP_TUNNEL` 0x29、`L2TP_IP` 0x2a。
- 谁写这些表：扫描三份 `np.ko` 中所有调用 `se_eram_table_set` / `se_hash_table_set` / `se_sdt_write`
  的函数。表号是常数的，记下表号；表号来自变量的调用者只有建表、自测和 `ppu_msoft_debug_*` 调试接口。
  这几个函数都不导出，所以只有 `np.ko` 自己能写这些表。
- 微码：扫描全部 SDT 查表字（`0x00180618…`，表号在 bits 27:20），以及协议常数的 `CBR` 比较
  和以太类型写入字。

### 结果

| 类型 | 原厂微码 | 原厂驱动（`np.ko`） | 原厂是否硬件卸载 | ZWRT-Mod |
|---|---|---|---|---|
| DS-Lite / 4in6 | `mcode_intel`：封装 3079..3120（288 `CBR ->3079 if r32[30+:2]==1`），解封装剥头 3047..3070（805 `==2`）；`mcode_mtk`：2496..（343）/ 2464..（858） | `dslite_sip/dip/hl_table_set` 写 SDT 0x14/0x15/0x19；`wanid_table_write` 写 SDT 0x02，第 3 字 bits 31:30 = 1 封装 / 2 解封装 | **双向** | 已硬件（`zfp-tnl`，含 PPPoE+4in6） |
| VXLAN-WAN（运营商 WAN 跑在 VXLAN 里） | `mcode_intel`：上行封装 3714..3851（320 `CALL 3714 if r32.24`，IPv6 外层 3715 `if r32.25`，3719 查 SDT 0x11，3770 查 0x40）；`mcode_mtk`：3118..（375）。三份 `mcode_mtk` 与 `mcode_intel` 里都没找到下行解封装：没有 UDP 4789 / VNI 比较，也没有剥 50/70 字节的立即数（只看了立即数，未证明不存在） | `vxlan_mac/ip/udp_table_set` 写 SDT 0x0f/0x10/0x11；G100P 另有 IPv6 外层 0x40/0x41/0x42（AV5 没有）；WANID 第 3 字 bits 25:24；`zte_api_fast_l3_session_add` 里有 `isUpVxlanFlag` / `isDnVxlanFlag`（只打印）和 `isVxlanv6` | 上行封装：**是**。下行：**未核实** | 没做（驱动只清 VXLAN 模式位）；`vxlan` 网卡走软件快转 |
| EoGRE（gretap，GRE 0x6558） | 只有 `mcode_intel` 有，而且**两个方向都有**：入口 42/591 `BR 2838 if r11.9`（r11 来自 meta+92），2868 比较 GRE 协议 0x6558，2838..2976 剥外层并按内层重查流表；出口 2991..3046（341/888 `BR 2991 if c9.21`）在原帧前插入 24 字节（IPv4 20 + GRE 4，头内容来自 3006/3008 的查表结果，表号未认出），3018 用 op 0x68 算外层校验和，3023 写 0x0800，3024..3036 再加外层以太网头（可带 VLAN）。三份 `mcode_mtk` 两个方向都没有 | 三份都没有函数写 SDT 0x18（`GRE`） | AV5 / G1615：**否**（微码里没有）。G100P：未评估 | 没做；`gretap` 走软件快转 |
| L2TP / PPTP（PPP over UDP 1701 / 增强 GRE） | 两份都有完整代码。`mcode_intel`：入口解析 3131..3162（638 `CALL 3131 if c11.5`；3136 比较 UDP 1701，3150 比较 proto 47，3137/3151 比较 PPP 0x0021）；出口剥头 3163..3199（806 `CBR ->3163 if r28.31`）；上行封装 3200..3269（289 `CBR ->3200 if r29.31`，3219 查 SDT 0x2a，3230/3231 外层 TTL+proto `0x4011` / `0x402f`）。`mcode_mtk` 2548..2686 同构（整体偏移 -583）（2553/2567 比较，2636 查 SDT 0x2a） | **三份 `np.ko` 都没有生产代码写 SDT 0x29 / 0x2a**。流表项（`fast_table_entry_print`）有 `l2tp`（半字 28 bit 10）、`l2tp_tunnel_id`（字 0 bits 30:26）、`l2tp_action0/1`（字 0 / 字 16 的 bit 31），与微码的 r29[26+:5]、r29.31、r28.31 对得上。G100P 那份 `fast_hashinfo_set` 有一处写 bits 30:26 的 `bfi`，AV5 那份没有 | 上行：**否**（封装要读 SDT 0x2a 模板，原厂从不写）。下行：剥头只靠流表项位，不查表，原厂可能在用，**未核实** | 不做 |
| 6in4 / 6rd | 没有查 SDT 0x16 / 0x26 的字，没有 IP proto 41 比较 | 没有写入函数；`tm_6rd_sip_set` 只打印 "not support now"；`g_v6rdSet` / `g_v6rdDel` 是没有代码引用的 1 字节变量 | 否 | 软件快转 |
| IPIP / GREv0 | 没有 proto 4 比较；SDT 0x18 没人查 | 没有写入函数 | 否 | 软件快转 |
| WireGuard / OpenVPN / TUN | 无 | 无 | 否 | flowtable 纯软件成员 |
| IPsec | PPU 不转发 ESP；原厂 `ipsec.ko` 是 BTTL SEC 加解密引擎（ESP/AH 编解码，`cbc/ctr/gcm/ccm(aes)`） | — | 只加解密，不转发 | 加解密已用 BTTL SEC（257/258）；转发走软件快转 |

### 结论
- 在已评估的原厂镜像（AV5 两个版本、G1615）里，能证明双向硬件卸载的隧道只有 DS-Lite / 4in6，
  ZWRT-Mod 已经在硬件里做了。
- 内核的 nft 流永远是双向的（`NF_FLOW_HW_BIDIRECTIONAL`），任一方向不能硬件化，整条流都不下发。
  所以只有一个方向的原厂代码单独拿不到硬件流。
- 还没定的三项：
  - **VXLAN-WAN**：上行封装确定。下行在微码里没找到专用解封装，但上面的扫描只看立即数，而 L2TP 剥头
    用的是寄存器里的长度，所以"没有下行"并没有证明。原厂 `zte_api_fast_l3_session_add` 的
    `isDnVxlanFlag`、`vxlan_in_pkt_cnt` 计数、`tm_vxlan_udf_table_set` 的用途都还没查清。
    如果下行也在硬件里，它就是一项原厂双向而我们没做的类型。另外它是运营商 WAN 模式（ONT 的 WAN
    跑在 VXLAN 里），不是 OpenWrt 普通 `vxlan` 网卡的用法。
  - **EoGRE**：`mcode_intel` 两个方向都有，但三份 `mcode_mtk` 都没有，三份 `np.ko` 也没有写 GRE 表的代码。
    G100P 原厂微码 `mcode_mtk7992.bin` 没有评估。
  - **L2TP / PPTP**：上行封装原厂不可能在用（没人写 SDT 0x2a），所以最多是单向（下行），不是双向候选。
- 6in4 / 6rd / IPIP / GREv0 / WireGuard / OpenVPN / TUN，以及 IPsec 的转发：原厂都没有硬件代码，
  只走软件快转。
