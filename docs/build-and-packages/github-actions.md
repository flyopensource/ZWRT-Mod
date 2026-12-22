# 用 GitHub Actions 编译全部固件包

工作流：`Build firmware packages`（[`firmware-build.yml`](../../.github/workflows/firmware-build.yml)）。只能手动触发，不会定时运行，也不会因为推送而运行。适合在某个版本稳定后，或上游更新已经复核、确认不影响自定义功能后，一次编出所有包。

**编出来的包都没有在设备上验证过。** 工作流不会改动 Latest，也不会改动机型仓库的 `firmware/`。

## 触发

网页：仓库的 Actions → `Build firmware packages` → `Run workflow`，分支选 `next`。

命令行：

```bash
gh workflow run firmware-build.yml -R vhu231/ZWRT-Mod --ref next -f ref=next -f packages=all
```

| 输入 | 默认 | 说明 |
| :--- | :--- | :--- |
| `ref` | `next` | 要编译的分支、标签或完整的提交 SHA |
| `packages` | `all` | 要编译的包，用空格或逗号分隔，见下表 |
| `config_only` | 关 | 只展开并上传每个包的 `.config`，不编译，也不使用缓存 |
| `prerelease` | 关 | 把编译成功的包合并发布为一个 Pre-release，标签是 `ci-日期-提交-运行编号` |

运行工作流时分支要选 `next`：在其他分支上存的缓存，`next` 读不到。要编译别的版本，改 `ref` 输入。

## 选择包

| `packages` 的写法 | 选中 |
| :--- | :--- |
| `all` | 全部 |
| `own` | 三个自有机型的 8 个包（同时会打包 G100P 的 zttl 套件） |
| `default` | 其余机型，用仓库默认配置 |
| `g7615av5`、`g100p`、`f7005mv3` | 该机型的所有包 |
| `g100p-lite`、`zte_f7615uv3b`、`skyworth_*` | 按包名、设备名或通配符选 |

写错名字会直接报错，不会悄悄少编。

| 自有机型 | 包 |
| :--- | :--- |
| G7615AV5 | `g7615av5-full`、`g7615av5-lite`、`g7615av5-transit` |
| G100P-17N3 | `g100p-full`、`g100p-lite`、`g100p-migrate`；Full 和 migrate 都成功时另有 `g100p-zttl` |
| F7005MV3 | `f7005mv3-full`、`f7005mv3-transit` |

自有机型使用机型仓库 `main` 的构建脚本和 overlay。编译旧版本源码时，当前的 overlay 不一定匹配。

其余机型从 `target/linux/zte/image` 的 `TARGET_DEVICES` 自动读出，上游新增机型后不用改工作流。在源码目录里可以直接看列表：

```bash
bash .github/firmware/matrix.sh . all
```

最后一列是 `ram` 的只有内存启动镜像（initramfs），因为该机型的配方没有定义刷写镜像；`blob` 表示刷写镜像还需要源码里没有的原厂文件，同样只会得到内存启动镜像。

## 下载

运行页面底部的 Artifacts，每个包一个，名为 `firmware-<包名>`，保留 14 天：

- 固件（`.bin` 或 `.itb`）
- `.manifest`：软件包清单
- `.config`：完整编译配置
- `.build-info.txt`：版本号，以及源码、机型仓库、各 feed 的提交
- `SHA256SUMS`

也可以用命令下载：

```bash
gh run download <运行编号> -R vhu231/ZWRT-Mod -p 'firmware-g7615av5-*'
```

运行页面的 Summary 列出每个包的结果。一个包失败不影响其他包；失败的包会上传 `logs-<包名>`。只想重试失败的包，点 `Re-run failed jobs`。

## 缓存

只有 `Prepare the shared caches` 这个 job 写缓存，各个包只读取：

| 缓存 | 何时重建 |
| :--- | :--- |
| `fw-toolchain-*`：host 工具和交叉工具链 | `tools`、`toolchain`、`include`、`config`、`target/linux/generic` 等变化时 |
| `fw-dl-*`：源码下载 | 文件列表变化时 |
| `fw-ccache-*`：编译缓存，内容是 G7615AV5 Full 加所有机型的软件包 | 每个新提交一份，从上一份接着用 |

同一个提交再编一次时三份都命中，准备步骤会直接跳过。GitHub 会清除 7 天没有使用的缓存，每个仓库总共 10 GB，所以隔很久再编等于从零开始。
