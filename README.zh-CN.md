<div align="center">

<img src="assets/icons/png/everytwins-128.png" width="96" alt="EveryTwins icon" />

# EveryTwins

秒级全盘扫描重复文件 —— 基于 Everything 1.5 与 BLAKE3 的 Windows 原生查重工具。

[![Release](https://img.shields.io/github/v/release/lsy223622/EveryTwins?include_prereleases&style=flat-square)](https://github.com/lsy223622/EveryTwins/releases)
[![Platform](https://img.shields.io/badge/platform-Windows%20x64-0078D6?style=flat-square)](https://github.com/lsy223622/EveryTwins/releases)
[![Requires](https://img.shields.io/badge/requires-Everything%201.5%2B-orange?style=flat-square)](https://www.voidtools.com/)
[![License](https://img.shields.io/badge/license-GPL--3.0-blue?style=flat-square)](LICENSE)

[English](README.md) · **简体中文**

<br />

<img src="docs/screenshots/everytwins-demo.png" width="900" alt="EveryTwins Win32 界面实测截图：展示已确认重复组、展开目录路径、勾选框及右侧文件预览" />

</div>

> **演示目录实测（68 个混合大小文件，总计 678.95 MiB）：** Everything 1.5 在查询阶段即直接排除 25 个唯一文件，返回 **19 组重复文件（共 43 个文件，重复文件总占用 672.58 MiB）**；每组保留 1 份，可清理 **24 个冗余副本（预计可释放 367.79 MiB）**。
>
> | 验证模式 | 实测耗时 | 磁盘内容读取量 | 扫描结果 |
> | --- | --- | --- | --- |
> | **仅元数据**（CLI） | **~0.20 – 0.34 秒** | 0 B | 19 个同尺寸候选组（43 个文件） |
> | **采样哈希**（CLI） | **~0.23 – 0.51 秒** | 24.40 MiB（大文件仅读 5 × 64 KiB 窗口） | 命中全部 43 个候选 |
> | **完整 BLAKE3-256**（GUI / CLI） | **~0.72 秒**（GUI 热缓存 0.72–1.13 秒；CLI 冷盘首读 9.39 秒） | 采样 24.40 MiB + 完整读取 652.55 MiB（29 个小文件直接复用摘要，零重复读取） | 确认全部 19 组重复文件 |

---

## 为什么做 EveryTwins？

传统重复文件查找工具一上来就要递归遍历整个磁盘目录来统计文件大小，盘一大动辄等好几分钟。如果你本来就装了 [Everything](https://www.voidtools.com/)，这一步其实早就做好了。

EveryTwins 直接通过官方 SDK3 命名管道查询正在运行的 **Everything 1.5** 索引，按大小流式输出候选组，只在真正需要校验文件内容时才去读盘。

- **秒级全盘发现** —— 直接复用 Everything 1.5 索引，不再递归遍历文件系统。
- **极低内存占用** —— 每组内存元数据默认上限 4,096 条，超大组自动写入当前会话专用临时存储，结束后自动清理（受限 CLI 模式下最低约 2 MB 私有内存）。
- **大文件极速初筛** —— 先用 5 窗口 BLAKE3-256 采样（5 × 64 KiB = 320 KiB）过滤掉不同文件，命中后再按需做完整哈希或逐字节比对。
- **安全可审计清理** —— 只移入 Windows 回收站（`FOFX_RECYCLEONDELETE`），绝不静默改为永久删除；每组至少保留一份；清理前复核文件身份，并写入 UTF-8 JSONL 审计日志。
- **原生 Win32 界面 + CLI** —— 无 Electron / WebView 开销，支持虚拟列表、资源管理器风格预览与右键菜单、暂停/继续/停止，启动时自动适配系统语言（简体中文 / 英文）。

## 运行要求

- **系统：** Windows x64
- **前置依赖：** 已安装并在后台运行 [Everything 1.5+](https://www.voidtools.com/)，且与 EveryTwins 处于**相同的 Windows 用户账户和权限级别** *（发行包内不自带 Everything）*。
- **扫描范围：** 本地固定 **NTFS / ReFS** 卷上的已索引普通文件。重解析点、不支持的卷以及范围外路径会自动跳过并计数。

## 快速开始

1. 从 [GitHub Releases](https://github.com/lsy223622/EveryTwins/releases) 下载便携版 x64 ZIP 并解压。
2. 确认 **Everything 1.5** 正在后台运行。
3. 运行 `everytwins_gui.exe`。
4. 选择扫描范围（**全部已索引的文件** / **单个文件夹** / **自定义包含与排除**）、最小大小、扫描顺序、是否仅匹配同名文件以及验证方式，点击**开始扫描**。
5. 结果会边扫描边显示；核对后勾选要删除的副本，点击**清理勾选文件**。

## 验证方式怎么选

EveryTwins 把 Everything 返回的结果视为**候选**，而不是“已经确认重复”。你可以按速度和确定性需求自由切换：

| 模式 | 工作方式 | 适用场景 | 取舍说明 |
| --- | --- | --- | --- |
| **仅元数据** | 不读文件内容，仅按相同大小分组 | 快速盘点、检查范围与 Everything 连通性 | 最快，**不证明**内容相同 |
| **采样哈希** | 小文件算完整 BLAKE3-256；大文件读取 5 × 64 KiB 窗口 | 快速缩小排查范围，配合人工复核 | I/O 极少；大文件命中仍属候选 |
| **完整哈希** *（默认）* | 小文件算完整 BLAKE3-256（不重复读）；大文件先采样，命中后再算完整哈希 | 日常确认重复并安全清理 | 仅对采样命中的大文件读取全量内容 |
| **全字节比对** *（仅 GUI）* | 直接逐字节比对（大文件先采样筛选） | 要求绝对逐字节一致的场景 | I/O 成本最高 |

> **提示：** **扫描顺序**（从大到小 / 从小到大）决定先验证哪些大小组，而不只是控制列表排序。

## 清理机制与安全保护

- **每组至少保留一份：** 勾选整组时自动保留按路径字典序排在最前的文件；手动勾选同样受此约束。
- **单次批量确认：** 每批清理前弹窗确认一次。选择清理“仅元数据”或“采样哈希”候选时，必须明确确认，并在审计中记录 `userConfirmedCandidate:true`。
- **清理前二次复核：** 每次调用回收站前都会检查目标文件和保留文件是否仍为普通文件且身份一致（完整哈希组与全字节组还会重新校验内容）。
- **只进回收站：** 通过 Windows Shell `IFileOperation`（`FOFX_RECYCLEONDELETE`）执行；无法确认回收站语义或审计就绪时直接中止，绝不降级为永久删除。
- **可追溯审计：** 仅当 Shell 确认回收成功后才从结果列表移除对应行。完整 UTF-8 JSONL 日志保存在 `%LOCALAPPDATA%\EveryTwins\audit\recycle-bin.jsonl`。
- **逻辑大小与物理占用：** 主界面**预计释放**显示的是勾选文件的逻辑大小；硬链接和实际物理分配空间估算会记录在清理审计中。

## 命令行（CLI）用法

`everytwins_cli.exe` 是只读的发现与验证工具——它不会删除任何文件，也不提供全字节比对模式。

### 常用参数

| 参数 | 说明 |
| --- | --- |
| `--min-size <value>` | 最小文件大小（支持字节、`KiB`、`MiB`、`GiB`、`TiB`），默认 `1 MiB` |
| `--include <dir>` | 包含目录（可重复指定） |
| `--exclude <dir>` | 排除目录（可重复指定） |
| `--ascending` | 按从小到大顺序验证（默认从大到小） |
| `--limit <count>` | 输出指定数量的大小组后停止 |
| `--max-group-entries <count>` | 单组内存中最多保留的条目数，超出转入临时存储，默认 `4096` |
| `--sample-only` | 仅执行采样验证，大文件命中不继续完整哈希 |
| `--metadata-only` | 跳过所有文件内容读取，仅输出同尺寸组 |
| `--help` | 查看帮助信息 |

### 示例

```powershell
# 仅元数据盘点 >= 1 GiB 的文件（最多输出 20 组）
.\everytwins_cli.exe --metadata-only --min-size 1GiB --limit 20 --include D:\Photos

# 快速采样扫描（从小到大，排除缓存目录）
.\everytwins_cli.exe --sample-only --min-size 100MiB --ascending --include D:\Photos --exclude D:\Photos\Cache

# 默认完整 BLAKE3-256 验证
.\everytwins_cli.exe --min-size 100MiB --max-group-entries 4096 --include D:\Photos
```

## 技术原理

```mermaid
flowchart LR
    A[Everything 1.5 索引] --> B[SDK3 分页查询]
    B --> C[范围与文件类型复核]
    C --> D[流式大小分组]
    D --> E[按选择执行验证]
    E --> F[Win32 虚拟列表界面]
    F --> G[用户显式勾选]
    G --> H[清理前置检查与审计]
    H --> I[Windows 回收站]
```

<details>
<summary>展开查看底层细节：存储阈值、五窗口采样、句柄身份校验与线程隔离</summary>

- **精确目录边界：** 收到 Everything 返回后重新按目录边界校验包含/排除规则，避免 `D:\Photo` 误匹配 `D:\Photos`。
- **按存储类型划分全读阈值：** 不超过阈值的文件直接完整读一次计算 BLAKE3-256（无寻道惩罚本地盘 `4 MiB`、有寻道惩罚或未知本地存储 `32 MiB`、哈希层网络存储分类 `64 MiB`）。
- **五窗口采样：** 超过阈值的大文件读取开头、1/4、1/2、3/4 和结尾共五个 64 KiB 窗口，并在哈希输入中混入策略域、文件大小及窗口偏移/长度，与完整摘要严格区分。
- **同句柄身份校验：** 在读取内容前后通过同一个打开的 Win32 文件句柄检查文件大小、修改时间、卷序列号与 File ID，防止扫描期间文件被替换或修改。
- **界面与后台彻底解耦：** `ScanSession` 在 `std::jthread` 上运行查询、分组与验证，通过有界队列向 Win32 主循环分批投递不可变事件；缩略图预览和回收站清理各自使用独立 worker，不卡主界面。

</details>

## 从源码构建与测试

**环境要求：** Visual Studio 2022 Build Tools（含 C++ 与 CMake 组件）或同等 MSVC 工具链 + CMake 3.21+。

```powershell
# 构建 Release 版本（everytwins_gui.exe 与 everytwins_cli.exe）
.\scripts\Invoke-Build.ps1 -Configuration Release
```

构建产物路径：

- `.\out\build\vs2022-x64\Release\everytwins_gui.exe`
- `.\out\build\vs2022-x64\Release\everytwins_cli.exe`

运行隔离核心测试套件（仅使用临时目录夹具，不访问个人文件或回收站）：

```powershell
. .\scripts\Enter-BuildEnv.ps1
ctest --test-dir .\out\build\vs2022-x64 -C Debug --output-on-failure
```

关于 GUI 冒烟测试、安全实时查询边界和打包校验，请参阅 [TESTING.md](TESTING.md)。

## 当前限制

- 必须安装并运行 **Everything 1.5+**（不支持 Everything 1.4，也不会递归扫描磁盘）。
- 实际扫描顺序仅支持**按大小升序 / 降序**，暂不支持按路径或文件名优先调度。
- **全字节比对**仅在 GUI 中提供。
- 尚无持久化哈希缓存。
- 启动时根据 Windows 系统界面语言自动选择简体中文或英文；切换系统语言后需重启程序生效。

## 许可证与致谢

- 基于 **GNU General Public License v3.0** 开源 —— 详见 [LICENSE](LICENSE)。
- 核心依赖 [Everything 1.5 SDK3](https://www.voidtools.com/) 与 [BLAKE3](https://github.com/BLAKE3-team/BLAKE3) —— 详见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。
