# ZWRT 文档导航与各机型 TTL 刷机教程总览

本目录汇总 ZWRT（面向 ZTE `ZX279133` / `ZX279132` 的开源统一适配项目）的 **开发者适配与 PR 提交标准规范**，以及全部受支持机型的 **TTL 串口刷机办法、分区保护红线与避坑说明**。

> [!TIP]
> **开发者与社区贡献者必读**：
> - 🛠 **[`new-device-and-pr-guide.md`](new-device-and-pr-guide.md) — ZWRT（v4.0 / ZFP V4.0）新机型适配与 Pull Request 提交标准规范**（含原厂 10 项硬件真值采集清单、通配准入 `.dts` + `community/*.mk` 模板与通用功能扩展规范、`ZFP V4.0` 四分区指令槽「登记 · 注册 · 销毁」生命周期红线、补丁 `100% 0-offset` 归口折叠门禁与实机 `zwrt-ppu-selftest` 验收流程；**提交任何 PR 前必读**）。
> - **[`experimental-hooks.md`](experimental-hooks.md) — 默认关闭的实验性口子一览**（原厂没有对应硬件路径的自研功能：只编译进固件、默认不启用、未实机验证；列出每个口子的开关、PPU 槽位、打开后写什么和已知限制）。文末《已转为正式功能（本轮）》一节说明本轮转为默认开启的三项：FTTR 硬件 DBA、带标签 LAN/PON 转 Wi-Fi（D-21 tagged）、有线同口路由回环（自研，偏离原厂），以及它们的关闭方法。

> [!WARNING]
> **刷机前必读安全红线**
> 1. **必须使用 3.3V USB-TTL**（严禁使用 5V 电平），**仅接 `TX` / `RX` / `GND` 三线，严禁接 `VCC`**，避免烧毁 SoC UART 引脚或倒灌主板。
> 2. **串口参数全机型统一**：波特率 `115200`、数据位 `8`、停止位 `1`、无校验（`8N1`）、硬件与软件流控全部关闭（`None`）。
> 3. **严禁擦写原厂只读与光校准分区**：如 `boot` / `u-boot`、`others`、`parameter tags`、`GN25L95_datas`、`wlan`、`usercfg`、`bbt_reserved` 等（各机型偏移各不相同，**严禁跨机型套用 U-Boot `mtdparts` 或 `nand` 擦写命令**）。
> 4. **先备份再刷写**：进入内存版 `initramfs.itb` 后，请务必先用 `cat /proc/mtd` 核对分区并备份全部只读/校准分区，留存原厂恢复手段。
> 5. **U-Boot 环境变量（`mtdparts` / `bootcmd`）一律放在内存版刷完正式包之后修改**：所有需改 `env` 的 `nand-ubi` 机型，首次上机请先在**不修改、不保存（不执行 `saveenv`）**原厂 `env` 的前提下 TFTP 引导 `initramfs.itb`；待内存版验证正常、完成备份并执行 `sysupgrade -n` 刷入正式固件触发重启时，再中断进入 U-Boot 修改并 `saveenv` 保存环境变量（避免内存版异常时因提前改掉 `zxboot` 导致无法回原厂）。

---

## 一、全机型 TTL 刷机速查表

| 机型名称 | Target Profile | 验证状态 | 引导 / 分区方案 | 刷机文档 |
| :--- | :--- | :--- | :--- | :--- |
| **ZTE ZXSLC SR1010** | `zte_zxslc-sr1010` | 已实测 | 原厂双槽（Web / `sysupgrade` 直刷，免拆机） | [ttl-flash-sr1010.md](ttl-flash-sr1010.md) |
| **ZTE ZXSLC SR1010 Max** | `zte_zxslc-sr1010-max` | 已实测 | 合并大空间单槽（`16M kernel + 106M ubi`） | [ttl-flash-sr1010.md](ttl-flash-sr1010.md) |
| **ZTE ZXSLC SR7420** *(问天 BE7200 MAX，Wi-Fi 7)* | `zte_zxslc-sr7420` | v4.0 已实测（WiFi 客户端/2.5G 对端吞吐未测） | 原厂双槽（A 槽保留原厂作回退，命令行 `fw_flashing -f` 首刷 B 槽，trial + `bootfail` 回退） | [ttl-flash-sr7420.md](ttl-flash-sr7420.md) · [机型简介](sr7420.md) |
| **STAR SG350H** *(兼容 SG351 / SG350 v1.1)* | `star_sg350h` | 已实测 | `zxboot-ubi`（免改 U-Boot 环境变量，`conf@00080002`） | [ttl-flash-sg350h.md](ttl-flash-sg350h.md) |
| **CMDC HX5-9saLite** *(OEM F627 V6.0)* | `cmdc_hx5-9salite` | 已实测 | `zxboot-ubi`（免改 U-Boot 环境变量，FIT 内含按 SOFT VID 生成的多个配置节点） | [ttl-flash-hx5-9salite.md](ttl-flash-hx5-9salite.md) |
| **CMDC DCMG150** *(Combo PON + FTTR 下行 + Wi-Fi 6；[已知问题](ttl-flash-dcmg150.md#九已知问题))* | `cmdc_dcmg150` | 测试 / 已实机点亮 | `zxboot-ubi`（免改 U-Boot 环境变量，FIT 内含 `conf@02080002` 及回退节点） | [ttl-flash-dcmg150.md](ttl-flash-dcmg150.md) |
| **Skyworth SK-D840N** *(移动无 Wi-Fi)* | `skyworth_sk-d840n` | 已实测 | `zxboot-ubi`（免改 U-Boot 环境变量，`conf@133`） | [ttl-flash-sk-d840n.md](ttl-flash-sk-d840n.md) |
| **Skyworth SK-D847N** *(移动 Wi-Fi 6)* | `skyworth_sk-d847n` | 已实测 | `zxboot-ubi`（免改 U-Boot 环境变量，`conf@133`） | [ttl-flash-sk-d847n.md](ttl-flash-sk-d847n.md) |
| **ZTE ZXHN F7005MV3** *(移动)* | `zte_f7005mv3` | 已实测 | `nand-ubi`（需改 U-Boot 环境变量，`16M kernel + 233M ubi`） | [ttl-flash-f7005mv3.md](ttl-flash-f7005mv3.md) |
| **ZTE ZXHN F7005TV3** *(电信)* | `zte_f7005tv3` | 已实测 | `SecBoot nand-ubi`（**需改 env**，`16M kernel @ 0x1700000 + 216M ubi`，保留 `4M parameter tags`） | [ttl-flash-f7005tv3.md](ttl-flash-f7005tv3.md) |
| **ZTE ZXHN G7615** *(CU / CT)* | `zte_g7615` | 测试 / 未实机验证 | 64-bit FIT `conf@132SG`（暂仅产出 `initramfs.itb`） | [ttl-flash-g7615.md](ttl-flash-g7615.md) |
| **ZTE ZXHN G7615AV5** *(FTTR 主网关)* | `zte_g7615av5` | 已实测 | SecBoot `nand-ubi`（**需改 env**，`16M kernel @ 0x1700000 + 217M ubi`） | [ttl-flash-g7615av5.md](ttl-flash-g7615av5.md) |
| **Skyworth SK-D849N CU** *(联通)* | `skyworth_sk-d849n-cu` | 测试 / 未实机验证 | SecBoot `nand-ubi`（**需改 env**，`22M kernel @ 0x200000 + 224M ubi`） | [ttl-flash-sk-d849n-cu.md](ttl-flash-sk-d849n-cu.md) |
| **ZTE ZXHN F7615UV3b** *(联通 FTTR 主网关)* | `zte_f7615uv3b` | 测试 / 实机验证中 | SecBoot `nand-ubi`（**需改 env**，`16M kernel @ 0x1700000 + 216M ubi`） | [ttl-flash-f7615uv3b.md](ttl-flash-f7615uv3b.md) |
| **ZTE ZXHN F7615MV3** *(移动 Wi-Fi 6 光猫，vid=29)* | `zte_f7615mv3` | 已实测 | SecBoot `nand-ubi`（**需改 env**，`16M kernel @ 0x1700000 + 216M ubi`） | [ttl-flash-f7615mv3.md](ttl-flash-f7615mv3.md) |
| **ZTE ZXHN G7615V2** *(联通 FTTR 主网关)* | `zte_g7615v2` | 测试 / 未实机验证 | SecBoot `nand-ubi`（**需改 env**，`16M kernel @ 0x1700000 + 216M ubi`） | [ttl-flash-g7615v2.md](ttl-flash-g7615v2.md) |
| **ZTE ZXHN F7015UV3b** *(联通无 Wi-Fi)* | `zte_f7015uv3b` | 测试 / 未实机验证 | SecBoot `nand-ubi`（**需改 env**，`16M kernel @ 0x1700000 + 216M ubi`） | [ttl-flash-f7015uv3b.md](ttl-flash-f7015uv3b.md) |
| **ZTE ZXHN G7715V5** *(移动 FTTR Wi-Fi 7 主网关)* | `zte_g7715v5` | 已实测 | SecBoot `nand-ubi`（**需改 env**，`16M kernel @ 0x1700000 + 217M ubi`） | [ttl-flash-g7715v5.md](ttl-flash-g7715v5.md) |
| **CMCC FXM6000** *(移动繁星 FTTR Wi-Fi 6 主网关，并行 Denali NAND)* | `cmcc_fxm6000` | 测试 / 未实机验证 | `zxboot-ubi`（**免改 env**，`32M kernel1 pure-FIT + 185.375M 双段拼接 UBI`） | [ttl-flash-fxm6000.md](ttl-flash-fxm6000.md) |

---

## 二、通用准备清单

1. **硬件工具**
   - `3.3V` USB 转 TTL 模块（CH340 / CP2102 / FT232 等）及杜邦线。
   - 超五类/六类网线 1 根（电脑网口直连设备网口）。
2. **电脑端软件**
   - 串口终端：PuTTY、MobaXterm、SecureCRT、minicom 或 `screen`。
   - TFTP 服务端：Windows 推荐 **Tftpd64**；macOS / Linux 可使用系统 `tftpd` 或 `dnsmasq --enable-tftp`。
   - **防火墙**：请临时放行 **UDP 69** 端口或关闭本机防火墙，否则 U-Boot `tftpboot` 会持续超时打印 `T T T`。
3. **固件产物说明**（位于编译输出 `bin/targets/zte/zx279133/`）
   - `*-initramfs.itb`：内存运行版（RAM 引导），用于 TTL + TFTP 首次引导、备份原厂分区与救砖，重启后不写入闪存。
   - `*-squashfs-sysupgrade.bin`：正式持久化固件包，在内存版或已有 ZWRT 系统内通过 LuCI 或 `sysupgrade -n` 刷写至闪存。
   - *(注：自 2026-12-02 起，仓库已统一取消 `initramfs-factory.bin` 过渡包，请直接使用 `initramfs.itb` + `squashfs-sysupgrade.bin`。)*
   - *(**SR7420 例外**：首次安装不使用 TTL + TFTP，而是从原厂 A 槽命令行执行 `/bin/fw_flashing -f` 写入 `squashfs-sysupgrade.bin`；原厂 Web 上传自制包会报“完整性校验失败”，不可用。ZWRT 内升级用 `sysupgrade`（建议不带 `-n` 以保留配置）或 LuCI，写入当前 B 槽。详见 [ttl-flash-sr7420.md](ttl-flash-sr7420.md)。)*

---

## 三、通用网络配置参考（TFTP 阶段）

在大多数中兴系 U-Boot 中，通常使用如下直连 IP（以各机型实测默认值为准，必要时可用 `setenv` 修改）：

- **电脑静态 IP**：`192.168.1.100`
- **子网掩码**：`255.255.255.0`
- **默认网关**：`192.168.1.1`
- **设备 U-Boot IP**：`192.168.1.1`

进入内存版 ZWRT 后：
- **默认管理地址**：`http://192.168.1.1`
- **默认用户名 / 密码**：`root` / 无密码
