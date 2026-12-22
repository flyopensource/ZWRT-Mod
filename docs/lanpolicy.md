# LAN 设备分流和访问黑名单

面向使用 `br-lan` 的 ZWRT 主路由。AM40 在同一 IPv4 LAN，运行 AdGuard Home、Mihomo 和兼容的健康检查服务。客户端网关和 DNS 均指向主路由，AM40 自身的默认路由也指向主路由。请为 AM40 固定地址。

安装 `luci-app-lanpolicy` 后，LuCI 增加「网络 → 设备分流管理」和「网络 → 设备访问黑名单」。初次安装总开关关闭，不改写 LAN、DHCP、DNS 上游或 IPv6 设置。Actions 的 LAN policy 工作流只生成此应用的 APK、临时公钥和校验文件。应从可信的构建记录下载，在受限临时目录通过绝对路径指定 `apk --keys-dir`，验签、模拟安装、确认依赖后安装。不需要永久信任构建公钥。

## 接入顺序

1. 检查路由器上 `ip -4 rule`、路由表 17440、标记位 0x400000、nft 表 `inet lanpolicy` 和 TCP/UDP 17501–17516 均未被其他功能占用。确认主路由访问 `http://<AM40 的 LAN IPv4>:18081/health` 返回独立的布尔字段 `dns` 和 `proxy`，并在 AM40 限制访问来源。
2. 在「设备分流管理」填入 AM40 地址，选择测试设备的真实 MAC 并启用。先检查 `ubus call lanpolicy status`、`ip -4 route show table 17440`、`nft list table inet lanpolicy`。两次连续健康探测后，确认 `/tmp/resolv.conf.d/lanpolicy` 指向 AM40。
3. 需要 DNS 自动回退时，备份原设置，在主 dnsmasq 实例设置 `option resolvfile '/tmp/resolv.conf.d/lanpolicy'` 和 `option localuse '1'`。确保 `noresolv` 为 0，清理冲突的全局上游。重载 dnsmasq 后检查实际解析和内网域名。切回原配置或卸载时，先恢复原来的 resolvfile、localuse 和上游并重载 dnsmasq，再停止服务。
4. 在「设备访问黑名单」按 MAC 添加域名、IPv4、IPv6 或 CIDR。域名只填主机名，自动包含子域名。建议从已确认的升级主机开始。整站或共享 CDN 规则可能影响其他功能。
5. 保存并应用后刷新查看状态。使用客户端自己的 DNS 查询验证允许和拒绝两种结果，再对照另一台不受限的设备。更换随机 MAC 后需要重新核对名单。使用 IPv6 白名单时，另行核对委派前缀、AAAA 解析和 IPv6 路由。

## 运行方式与边界

- 每 15 秒探测一次，DNS 和代理独立判断，连续两次一致后切换。冷启动默认直连，备用解析器为 223.5.5.5 和 119.29.29.29。DNS 切换会通知主 dnsmasq 清缓存。代理健康时，对指定 MAC 的公网 IPv4 流量打标并通过独立路由表转给 AM40，同接口回程使用源 NAT。AM40、本地目的及私有网段不走该下一跳。服务临时关闭 IPv4 ICMP Redirect，停止时恢复。
- 更改策略或代理可用状态会重载 fw4 以重建流表，其他连接可能短暂回到软件转发。没有清空整个 conntrack 表，原有连接可能需要重连。切换后既要测新连接也要验证 NPU 已加速的旧连接。
- 每个配置域名规则的 MAC 启动一个无缓存的 dnsmasq，最多 16 个。普通 DNS 经主路由时，TCP/UDP 53 在通用重定向之前按 MAC 送往对应实例。命中域名返回 NXDOMAIN，其他查询继续交给主解析器。查看近期拒绝日志及 IP 规则的数据包计数即可，无需保存全部客户端的 DNS 日志。
- 限制作用于经过主路由的流量。同一二层直连 DNS、客户端缓存、应用内加密 DNS、直接访问 IP、MAC 变化都可能使域名规则失效。IP 拦截只限制转发。分流只覆盖 IPv4，开启公网 IPv6 的终端可能直接访问目标。
- 本地测试使用 `bash package/zte/luci-app-lanpolicy/tests/network.sh`。需要 Linux 用户和网络命名空间、iproute2、nft、dnsmasq、dig、ping 和带 uci/fs 的 ucode。模拟健康端点和 fw4 重载，实际测试下一跳、源 NAT、双栈拦截及故障切换。真实 PON、代理服务器、硬件卸载和 LuCI 操作仍需在目标环境验收。
