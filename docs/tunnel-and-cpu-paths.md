# 隧道与 CPU 路径：哪些在 NPU 硬件里，哪些不在

本文记录 ZX279133 / ZX279132 NPU 对各类隧道和"本质 CPU"路径的硬件能力（来自原厂 `np.ko`、`plat_132.ko`、
`mcode_intel.bin` 与 AV5 / G1615 原厂 `mcode_mtk.bin` 的逆向），以及 ZWRT-Mod 在没有硬件可用时做的优化。

## 一览

| 路径 | NPU 硬件 | ZWRT-Mod 现状 |
|---|---|---|
| DS-Lite / 4in6 | 有（原厂微码 + `zfp-tnl`） | 硬件转发 |
| 6in4 / 6rd / IPIP / GREv0（路由器终结） | 原厂没有现成代码（没有微码读 WANID 的 `m_6rd` / `m_gre` 位，`np.ko` 的 6rd 接口只打印 "not support now"），但流水线能做：原厂 EoGRE 下行就是微码剥头 + 内层重解析 + 查表，见下文 | 软件 `nf_flow_table` 两段式快转（319，软件解封装/封装）+ `zfp-tnl-rss` 分核；6in4 硬件解封装已设计，待台架确认两个点 |
| WireGuard（`wg0`） | 无（ChaCha20 在 CPU） | 隧道网卡作为 flowtable 纯软件成员，双向走软件快转（760/761/fw4 007） |
| IPsec xfrm 接口 | 加解密可走 BTTL SEC；转发无 | 同上，xfrm/vti 进 flowtable 软件快转 |
| OpenVPN（`tun` / DCO `ovpn`）、用户态 TUN 代理 | 无 | 同上；`ovpn` 保持 NEIGH 发送（多 peer 需要路由 nexthop） |
| VXLAN（路由或桥接） | 原厂微码只有 "VXLAN-WAN" 上行封装（PC 3714..3851，SDT 0x0f/0x10/0x11，v6 外层 0x40..0x42），下行解封装尚未定位 | 软件快转（vxlan 网卡进 flowtable）；硬件映射待做 |
| EoGRE（gretap，GRE 0x6558） | 原厂微码有下行解封装（PC 2838..2940） | 软件快转；硬件映射待做 |
| GRE / 裸 ESP 穿透（不终结） | 无：快速键只有 TCP/UDP，其它协议在异常计数表里记为上送 | CPU（NAT-T IPsec 是 UDP，已硬件卸载） |
| 本机终结流量（iperf3、Samba、LuCI） | IDM 发送描述符只有单缓冲 | 软件 GSO（见下） |

## 隧道网卡作为纯软件 flowtable 成员

`nf_flow_table` 只有在流的最终出口设备是 flowtable 成员时才建快转（软件和硬件都是）。以前 `wg0`、xfrm、
`tun`、`ovpn`、`vxlan0` 永远进不了成员表：硬件模式下 fw4 对每个设备做 `flags offload` 试探，fnoffload 的
间接块回调拒绝所有非 NPU vport；软件模式下 fw4 补丁 005 按名字排除；319 又按 kind 排除了 `tun`。
所以这些流每个包都要走完整 netfilter。

- `760-netfilter-flowtable-tunnel-netdev-members.patch`：`tun` 排除改为 `nf_flow_table.tun_fastpath`（默认 Y）；
  `ovpn` 保持 NEIGH 发送；硬件规则失败原因中，带 extack 文本的错误会替换同类无文本错误，
  `/proc/net/nf_flowtable_hw` 里看得到 NPU 的真实拒绝原因。
- `761-net-zx279133-fnoffload-tunnel-sw-members.patch`：fnoffload 只对 `TC_SETUP_FT`（不对 tc 块）把
  wireguard / xfrm / tun / ovpn / vti / sit / ipip / gre / gretap / erspan / ip6tnl / ip6gre / vxlan / geneve
  等 kind 绑定为 `sw_member`：回调立刻返回 `-EOPNOTSUPP`（每条流只缓存一次，不反复重试），
  不计入"最后一个 NPU 设备离开时清空硬件表"的判断。模块参数 `fnoffload.tunnel_sw_members`（默认 Y）。
  CTL 摘要多一行 `members npu=N sw=M tunnel_sw_members=1` 和每个 `sw_member dev=...`。
- firewall4 `007`：新默认选项 `firewall.@defaults[0].flow_offloading_tunnels`（默认 1）。
  软件模式只排除 PPP 载体（它们解析到下层设备）；硬件模式下隧道网卡由驱动接纳则保留，驱动拒绝仍被试探滤掉。
  设为 0 恢复旧行为。

注意：这是 CPU 上的软件快转，省掉的是 netfilter 逐包遍历，不是硬件转发。WireGuard / OpenVPN 的加解密
本来就在 CPU（G30 "本质 CPU"）。

## 为什么不给 LAN 网卡开 `NETIF_F_SG`（G29）

- IDM 发送描述符（`struct zx279133_idm_desc`）只有一个 32 位缓冲地址和长度，没有链式字段。
- 原厂 `plat_132.ko` 的 `idm_cpu_tx` 只映射一个缓冲；`net_tcp_gso_tx` 为每个分段新分配一个 nbuf，
  拷贝头和负载后软件算校验和（`net_gso_checksum_upload`）。原厂也没有多缓冲发送。
- Linux 不开 SG 时走软件 GSO 生成线性分段，每段一次拷贝，与原厂一致。开 SG 再在 xmit 里 `skb_linearize`
  没有收益，所以维持现状。

## 6in4 硬件解封装：设计与阻塞点（G26）

结论：这条流水线**能**做 6in4 解封装，原厂 EoGRE 下行就是先例；但有两个点只能在台架上确认，
所以本轮没有把未验证的微码默认打开。Zone E2A 11448..11575（128 字）留给这项工作。

### 原厂先例（mcode_intel.bin）
- 入口：PC 42 `BR 2838 if r11.9`（字 `0x01080015858b3120`）和 PC 591（`0x01080128058b3120`），r11 来自 meta+92。
- PC 2838..2864：外层 IPv4 读 L3+9 的 proto（`0x0700c00028120520`），r3=20（`0x0100c00028008527`），
  `r10[26]=1`，`r6[16+:8] += r3`（`0x0601a034030000e7`，r6[16+:8] 是 L3 窗口偏移）。
  ALU 字段与驱动里的 `ZFP_XOR32_R2_R16_INSN` 一致：op 0x06，sub 0=ADD、2=SUB、4=XOR。
- PC 2920..2949：内层 IPv6 重新解析，构建 key，PC 2949 查流表。查表字 `0x0018000560800004`
  与主路径 PC 142/653 相同，IPv6 key 构建字与 PC 3312..3383 相同，所以 6in4 解封装后的流表项就是普通的
  IPv6 WAN→LAN 流，驱动侧不需要新的流格式。
- PC 2950..2976：命中尾部，`r20[16+:8] = r6[0+:8]`（新帧起点 = 内层 L2），长度减去剥掉的字节，跳 PC 667。

### 设计（约 84 字，可放进 128 字）
1. PC 42 / 591 改成 JMP 到各自的分派器（两份，分别回到 43 / 592）；写之前核对原厂字（同 GEM tail 的做法）。
2. 分派器：照抄 `BR 2838 if r11.9`；外层不是 IPv4、proto≠41、IHL≠5、MF/片偏移≠0、外层源/目的地址
   ≠ 已挂载隧道的端点，就跳回 43/592（CBR 目标都是原厂 PC，满足 <8192 的限制）。r3/r4 作临时寄存器：
   原厂 GRE 路径在回到 43 之前也会覆盖它们。
3. 前移 L3 窗口 20 字节（照抄 2849..2851），然后照抄 2921..2949 的内层 IPv6 key 构建和查表（目标重定位）。
4. 命中：照抄 2950..2976，跳 PC 667。
5. 按需挂载：只有存在带 flowtable 流的 sit 隧道时才挂钩；最后一个消失时恢复 42/591 原字并把槽位刷回 IDLE。
6. 驱动：对 sit 隧道、内层 IPv6 的 `FLOW_ACTION_TUNNEL_DECAP`，在 zfp-6in4 已挂载、端点匹配时按普通 IPv6
   WAN→LAN 流下发。

### 阻塞点（台架确认前不打开）
- **A：帧起点与以太类型。** EoGRE 命中尾部（PC 2964..2969）把新帧起点设为内层以太网头，6in4 没有内层 L2。
  把起点设在内层 IPv6 前 14 字节时，以太类型那 2 个字节是外层 IPv4 的目的地址低 16 位，除非出口编辑器
  根据 r10 的 L3 类型重写以太类型。原厂 DS-Lite 出口解封装（PC 3047..3070）的相关字（op 0x02 立即数 ALU
  3050..3055、`ST 0x6800` 3056/3059/3061）同样出现在 4in6 封装路径（3087/3090），树内没有任何语义说明。
  另一个办法是用 zfp-fttr 已有的 `st_pkt16 [h1+12] <- rN` 写 0x86DD，但 `h1` 的基址没有证据。
- **B：未命中路径。** 前移窗口、构建 key 之后未命中，原厂 EoGRE 跳 PC 2979（异常计数 0x54 并上送）。6in4 照此
  上送 CPU，但这时 r10 标的是内层 IPv6，ZWRT 的收包路径会不会因此给错校验和提示，没有核实过。

### 台架探测（约 1 小时，isp netns 接从机 lan2 作 6in4 对端）
1. 不挂载：确认 sit0 收包计数逐包上涨（基线）。
2. 只挂分派器（校验通过后直接跳回 43）：sit0 仍逐包上涨、其他 WAN 流量不受影响，验证挂钩和卸钩。
3. 打开完整程序、帧起点 = 内层 IPv6 前 14 字节：在 LAN 客户端 `tcpdump -e -xx` 看以太类型是否为 0x86dd、
   载荷是否完整（阻塞点 A）；不对就换 `st_pkt16` 写法。
4. 删掉 offload 的流：未命中的 6in4 包仍能到 sit0，ping6 正常（阻塞点 B）。

## 其他硬件后续
- IPIP、GREv0 解封装：分派器里多比较 proto 4 / 47（GRE 还要校验标志位、跳过 4 字节 GRE 头），其余与 6in4 相同。
- VXLAN-WAN：原厂微码的上行封装可复用，需补 vxlan `ndo_fill_forward_path`、319 的 VXLAN 外层类型、
  驱动写 SDT 0x0f/0x10/0x11 及流表项索引（最多 8 个），并定位下行解封装（原厂 `tm_vxlan_udf_table_set`
  暗示按端口 UDF 匹配）。
