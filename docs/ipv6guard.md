# G7615AV5 的 LAN IPv6 设备白名单

LuCI 入口为「网络 → IPv6 设备白名单」。功能默认关闭，需要同时使用本分支的 odhcpd-ipv6only、firewall4 和 luci-app-ipv6guard。仅安装页面无法启用策略。

## 通过 LuCI 安装

使用 `Build IPv6 guard APKs` 工作流的 `ipv6guard-apks` 构建产物。请核对来源、提交和 SHA-256。该工作流只构建用户态软件包，适配使用 APK 的 ZWRT 25.12、`aarch64_cortex-a53` 和本分支对应的运行库。不要在其他版本上强制安装。

1. 备份当前配置，保留有线管理连接。先确认现有的 `fw4 check` 通过。
2. 将同次构建的三个 APK 和 `ipv6guard.pem` 放入路由器独立的临时目录。进入该目录，用以下命令验证签名并检查安装计划。计划中应只有两个升级包和一个新包。
   ```sh
   apk verify --keys-dir "$PWD" ./*.apk
   apk add --simulate --no-network --repositories-file /dev/null --keys-dir "$PWD" ./*.apk
   ```
3. 验证通过后临时将本次公钥放到 `/etc/apk/keys/`，不要覆盖已有密钥。在「系统 → 软件包」依次上传并安装 `firewall4`、`odhcpd-ipv6only` 和 `luci-app-ipv6guard`。软件包升级可能短暂重载服务。
4. 无论安装成功与否，都移除本次临时添加的公钥。复查包版本、`fw4 check`、服务状态和原配置，刷新 LuCI 检查菜单。以后再升级系统包或固件时，需要重新核实是否仍包含这两处补丁。

## 启用顺序

1. 确认 WAN 拨号后获得可委派的 IPv6 前缀，LAN 的 RA 服务为服务器模式，已设置 IPv6 分配长度。测试网络中只保留一个 RA 和 DHCPv6 服务来源。
2. 在白名单中选择设备或输入网卡的单播 MAC，打开开关并保存应用。空名单拒绝全部 LAN 设备通过此路由转发 IPv6 单播流量。
3. 通过 `nft list chain inet fw4 ipv6guard` 检查 MAC 列表。通过 `ip -6 neigh show dev br-lan` 检查设备的链路本地地址，必要时让客户端重连。
4. 若 LAN 原先仅接受 `local` 前缀，确认白名单生效后，再在 LAN 高级设置里允许上游委派的前缀。页面不会改写 LAN 或 WAN 的网络配置。关闭白名单前，如需避免全网获取公网地址，请先恢复仅使用本地前缀的设置。

## 工作范围

- 两个服务共用 `/etc/config/ipv6guard` 中的 `lan` 段。启用时，odhcpd 根据内核邻居记录为每个 MAC 跟踪一个链路本地地址，周期通告和请求应答均使用单播。没有学到目标地址时不发送。沿用原有前缀变化和生命周期处理，暂停 LAN DHCPv6 和 NDP 中继，保留普通邻居发现。
- firewall4 在连接状态放行和流量卸载前检查从 LAN 转发到其他接口的 IPv6 单播包。这也影响经路由访问的其他子网及 VPN。允许的设备仍须通过原防火墙规则。IPv4、同一二层网段内通信和访问网关本身不受此规则限制。
- 移除设备后，客户端可能暂时保留旧地址和路由。规则重载沿用 fw4 的 flowtable 重建机制，其他设备的流也会重新进入加速流程，不清空全局 conntrack。返回 LAN 的包不能单独触发 IPv6 卸载。
- 使用随机 MAC 的设备需要固定该网络的 MAC 或重新登记。MAC 可被仿冒，本功能适合可信家庭 LAN，无法控制其他路由器发出的通告。

## 验证

使用已应用本仓库补丁的 firewall4 源目录，在支持非特权用户命名空间的 Linux 上执行：

```sh
bash package/network/config/firewall4/tests/test-ipv6guard.sh /path/to/patched-firewall4
```

测试在隔离网络中渲染并加载真实规则，检查手动设址、TCP 连接撤销、组播 RA 和 DHCPv6 出口拦截、关闭策略及 IPv4 连通性。测试使用模拟的接口和区域信息，不运行 odhcpd。

实机验收需抓取 LAN 侧 RA、RS 和 DHCPv6，分别检查名单内外设备首次连接、休眠重连、变更 MAC、移出名单和 PPPoE 重拨后的行为。另用长连接核对 NPU 卸载、撤销及吞吐。
