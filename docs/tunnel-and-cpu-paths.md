# 隧道与 CPU 路径：哪些在 NPU 硬件里，哪些不在

本文记录 ZX279133 / ZX279132 NPU 对各类隧道和"本质 CPU"路径的硬件能力（来自原厂 `np.ko`、`plat_132.ko`、
`mcode_intel.bin` 与 AV5 / G1615 原厂 `mcode_mtk.bin` 的逆向），以及 ZWRT-Mod 在没有硬件可用时做的优化。

## 一览

| 路径 | NPU 硬件 | ZWRT-Mod 现状 |
|---|---|---|
| DS-Lite / 4in6 | 有（原厂微码 + `zfp-tnl`） | 硬件转发 |
| 6in4 / 6rd / IPIP / GREv0（路由器终结） | 原厂没有现成代码（没有微码读 WANID 的 `m_6rd` / `m_gre` 位，`np.ko` 的 6rd 接口只打印 "not support now"），但流水线能做：原厂 EoGRE 下行就是微码剥头 + 内层重解析 + 查表，见下文 | 软件 `nf_flow_table` 两段式快转（319，软件解封装/封装）+ `zfp-tnl-rss` 分核；6in4 硬件：解封装可做，但内核要求双向，需先定单向下发或连封装一起做 |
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

## 6in4 硬件转发：分析、设计与阻塞点（G26）

结论：微码流水线**能**做 6in4 解封装（原厂 EoGRE 下行是先例，出口剥头可以照 DS-Lite 做）。
但只做解封装拿不到任何硬件流，见"真正的阻塞点"。本轮没有写 PPU 字，Zone E2A 11448..11575（128 字）
留给这项工作。下文标"推断"的地方没有在硬件上跑过。

### 真正的阻塞点：内核只下发双向都能硬件化的流
- `nft_flow_offload.c:182` 给每条 nft 流设 `NF_FLOW_HW_BIDIRECTIONAL`；`nf_flow_offload_add()` 先调
  `nf_flow_offload_unsupported()`，两个方向任一个不过 `nf_flow_offload_tuple_tun_supported()`
  （目前只认 IPv4-in-IPv6）就整条流不下发。
- 所以 6in4 要么同时做上行封装（插入 20 字节外层 IPv4 头，需要逐包算 IPv4 头校验和；原厂 4in6 封装
  PC 3079..3130 插的是 IPv6 头，没有校验和可抄；外层 IPv4 目的地址也没有现成的 WANID 字段，4in6 用的
  SDT 0x14/0x15 是 IPv6 地址），要么改核心，允许"下行硬件、上行软件"的单向下发
  （`flow_offload_rule_add()` 已有非双向分支，但只装 ORIGINAL 方向，LAN 发起的连接下行是 REPLY）。
- 两条路都要先做决定再写微码：A = 改核心单向下发 + 解封装（约 65 字），B = 封装 + 解封装（约 115 字，
  IPv4 校验和要用 PPU ALU 做反码加法折叠，进位/移位操作还没有确认）。

### 原厂先例（mcode_intel.bin）
- 入口：PC 42 `BR 2838 if r11.9`（字 `0x01080015858b3120`）和 PC 591（`0x01080128058b3120`），r11 来自 meta+92。
- PC 2838..2864：外层 IPv4 读 L3+9 的 proto（`0x0700c00028120520`），r3=20（`0x0100c00028008527`），
  `r10[26]=1`，`r6[16+:8] += r3`（`0x0601a034030000e7`，r6[16+:8] 是 L3 窗口偏移）。
  ALU 字段布局与驱动里的 `ZFP_XOR32_R2_R16_INSN` 一致（op 0x06，sub 4=XOR 有树内证据；sub 0=ADD、2=SUB 是推断）。
- PC 2920..2949：内层 IPv6 重新解析，构建 key，PC 2949 查流表。查表字 `0x0018000560800004`
  与主路径 PC 142/653 相同，IPv6 key 构建字与 PC 3312..3383 相同。推断：解封装后的流表项是普通 IPv6
  WAN→LAN 流（319 目前对 sit 解封装直接拒绝，没有现成的规则可对照）。
- PC 2950..2976：命中尾部；其中 2964..2969 把帧起点设到内层以太网头（EoGRE 专用，6in4 不要），2976 跳 PC 667。
- 出口隧道分派：PC 805 `CBR ->3047 if r32[30+:2]==2`，r32 是 WANID 表项第 3 字：bits 31:30 = 4in6 模式
  （驱动写 1=封装、2=解封装，3 没人写），27:26 = PPPoE 模式，25:24 = VXLAN 模式
  （`zx279133-np.c` 的 `ZX279133_WANID_*_MODE`）。ZWRT 的 `zfp-tnl` 已在 Zone G 5716 接管这一分派。
- DS-Lite 出口剥头（PC 3047..3070）：op 0x02 是"立即数加减"，立即数在 bits 29:14——3050/3051/3052 解出
  40（`r8[8+:8]-=40`、帧起点 `r20[16+:8]+=40`、长度 `r20[0+:16]-=40`），zfp-x2g5 的 5332/5340/5341 解出
  1/4/4，3074/3126 在 PPPoE 长度上解出 ∓40，三处一致。3066 `0x0300000040007fc9` 按 zfp-fttr 的 st_pkt16
  编码解为 `[h1-2] <- 0x0800`：h1 = 剥头后的 L3 起点，以太类型在 h1-2。这消除了旧稿的阻塞点 A：
  6in4 照抄 3048..3062，把 40 换成 20，以太类型写 0x86DD，`r10.4=0`、`r10.3=1`。

### 封装的原厂先例（方案 B，主会话 2026-12-19 选定）
- 原厂 VXLAN-WAN 的 IPv4 外层路径就是"插入 20 字节 IPv4 头 + 模板部分和 + 折入 tot_len"：PC 320
  `CALL 3714 if r32.24`（WANID 第 3 字 VXLAN 模式位），3715 `BR 3767 if r32.25`（IPv6 外层）。
  3718 `r6[0+:8] -= 20`；3719 SDT 查模板（结果 r48..r51）；3731/3732 `r4[0+:16] = r48[0..]`（模板部分和）、
  `r4[16+:16] = r20[0..]`（长度）；3734 `0x0680c0180404000f`（op 0x68）折叠成校验和到 r3；
  3737 `ST r20 -> +2`（tot_len，`0x040000a000000049`），3738 `ST r3 -> +10`（校验和，`0x0400001800000149`）；
  3739/3740 以太类型 0x0800 / 0x86DD。
- op 0x68 也是 IPv4 TTL 递减的增量校验和运算：PC 165..173 读 L3+10、`0x068140281f80000f`、写回 L3+10
  （同样的序列在 683..691、3495..3503、4986..4994）。这是 6in4 外层校验和要抄的已知可用字。
- 4in6 封装（3079..3120）给出"在已改写的 L2 之后插入外层头"的结构：3083 帧起点 -= 40，3084..3093 头指针设置，
  3097/3106/3112 SDT 取地址，3107..3114 按 8 字节寄存器对写头（`ST` 的寄存器字段 >>3 是寄存器对的低号），
  3115 长度 += 40，3117 `[h1-2] <- 0x86DD`（`0x0300000436e97fc9`）。6in4：前移 20、写 IPv4 模板、
  按 VXLAN 路径算校验和、`[h1-2] <- 0x0800`。20 字节不是 8 的整数倍，第三个寄存器对的后 4 字节要先读回
  内层 IPv6 第一个字再写。
- 出口分派：WANID 4in6 模式写 3，在 `zfp-tnl` 分派器（Zone G 5716）里加 `==3` 分支。r32 在各阶段被复用，
  没有可证明空闲的位来区分封装/解封装，所以解封装在入口命中时就剥头（照 EoGRE），模式 3 只表示封装。

### 设计（解封装部分，约 65 字，推断）
1. 入口：PC 42 / 591 改成 JMP 到各自的分派器（回到 43 / 592）；写之前核对原厂字。分派器先照抄
   `BR 2838 if r11.9`，再查外层 IPv4、proto 41、IHL 5、无分片、外层地址 = 已挂载隧道端点，不符跳回。
2. 前移 L3 窗口 20 字节（照抄 2849..2851），照抄 2921..2949 构建内层 IPv6 key 并查表；命中照抄
   2950..2963、2970..2976 跳 667（不剥头）；未命中跳 2979 上送。
3. 出口：WANID 4in6 模式写 3（新值）；`zfp-tnl` 分派器的 fall-through（5718 `JMP 806`）改为 JMP 到 E2A，
   用 `BR if r32.31` 选出模式 3，执行 20 字节剥头后跳 807。
4. 未核实：值 3 的 bit31 会让原厂其它 `BR if r32.31`（1795、2049、3871 ...）走"解封装"侧，含义未知；
   入口是 PPPoE 时 DS-Lite 走 3063 的 r10.13 分支，6in4 需要同样处理。

### 台架探测（等 A/B 决定后，isp netns 接从机 lan2 作 6in4 对端）
1. 不挂载：确认 sit0 收包计数逐包上涨（基线）。
2. 只挂分派器（校验通过后直接跳回 43）：sit0 仍逐包上涨、其他 WAN 流量不受影响，验证挂钩和卸钩。
3. 完整程序：LAN 客户端 `tcpdump -e -xx` 看以太类型 0x86dd、载荷完整；sit0 计数不涨，流的硬件计数上涨。
4. 删掉 offload 的流：未命中的 6in4 包仍能到 sit0，ping6 正常（ZWRT 收包校验和提示要对 IPv6 内层正确）。
5. PPPoE WAN 上的 6in4 重复 3、4。

## 其他硬件后续
- IPIP、GREv0 解封装：分派器里多比较 proto 4 / 47（GRE 还要校验标志位、跳过 4 字节 GRE 头），其余与 6in4 相同。
- VXLAN-WAN：原厂微码的上行封装可复用，需补 vxlan `ndo_fill_forward_path`、319 的 VXLAN 外层类型、
  驱动写 SDT 0x0f/0x10/0x11 及流表项索引（最多 8 个），并定位下行解封装（原厂 `tm_vxlan_udf_table_set`
  暗示按端口 UDF 匹配）。
