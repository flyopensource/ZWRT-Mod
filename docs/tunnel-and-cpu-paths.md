# 隧道与 CPU 路径：哪些在 NPU 硬件里，哪些不在

本文记录 ZX279133 / ZX279132 NPU 对各类隧道和"本质 CPU"路径的硬件能力（来自原厂 `np.ko`、`plat_132.ko`、
`mcode_intel.bin` 与 AV5 / G1615 原厂 `mcode_mtk.bin` 的逆向），以及 ZWRT-Mod 在没有硬件可用时做的优化。

## 一览

| 路径 | NPU 硬件 | ZWRT-Mod 现状 |
|---|---|---|
| DS-Lite / 4in6 | 有（原厂微码 + `zfp-tnl`） | 硬件转发 |
| 6in4 / 6rd / IPIP / GREv0（路由器终结） | 无：任何微码都不读 WANID 的 `m_6rd` / `m_gre` 位，`np.ko` 的 6rd 接口只打印 "not support now" | 软件 `nf_flow_table` 两段式快转（319，软件解封装/封装）+ `zfp-tnl-rss` 分核 |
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

## 硬件隧道的后续工作（G26）

- 6in4 / IPIP / GREv0 解封装：需要新的 `zfp-*` PPU 程序（WAN IPv4 解析处剥外层头再进现有五元组查找）。
  原厂没有可抄的代码，且挂错位置会影响全部 WAN 流量，需要台架时段（isp netns 作隧道对端）开发；
  届时在 Zone E2A 台账登记槽位。
- VXLAN-WAN：原厂微码的上行封装可复用，需补 vxlan `ndo_fill_forward_path`、319 的 VXLAN 外层类型、
  驱动写 SDT 0x0f/0x10/0x11 及流表项索引（最多 8 个），并定位下行解封装（原厂 `tm_vxlan_udf_table_set`
  暗示按端口 UDF 匹配）。
