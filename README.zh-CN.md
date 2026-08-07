# EveryTwins

[English](README.md)

## 核心优势

- **使用 Everything 全盘索引：** EveryTwins 直接利用本机 Everything 索引，在已建立索引的磁盘范围内发现候选文件，而不是递归扫描文件系统，从而节省海量扫描时间。
- **超低内存占用：** 通过有界的内存元数据和仅限当前会话的临时缓存，将扫描路径的资源占用控制在极低水平，内存占用约 **2 MB 起**，实际取决于运行环境和任务规模。
- **超大文件近乎瞬间比对：** 使用五窗口 BLAKE3 采样哈希，无需读取超大文件的全部内容即可快速比较。对于非对抗性输入，误判概率极低；事实上，除非有人故意构造，否则几乎不可能出现错误匹配。采样匹配结果只需人工快速确认即可进入清理前的复核流程。
- **高性能、低资源消耗：** 索引发现、有界内存和采样哈希结合起来，使 EveryTwins 成为面向全盘查找的高性能、低资源占用重复文件查找工具。

> 一款 Windows 原生重复文件查找器：利用本机 [Everything](https://www.voidtools.com/) 1.5 索引快速发现候选文件，再由 EveryTwins 按用户选择执行内容验证和安全清理。

程序启动时会根据 Windows 用户界面语言自动选择文案：中文系统使用简体中文，其他语言使用英文。本 README 是中文入口；上方链接提供内容对应的英文版本。

## 功能

- 使用官方 Everything 1.5 SDK3 命名管道接口，而不是递归遍历文件系统。
- 同时提供原生 Win32 GUI 和命令行验证器。
- 按文件大小流式输出同尺寸候选组，因此无需等待整个查询结束就能看到第一批有用结果。
- GUI 提供四种验证方式：仅元数据、采样哈希、完整哈希和全字节比对。
- 支持已索引文件范围、单文件夹扫描、自定义包含/排除目录、最小大小筛选、按大小优先扫描，以及可选的同名文件分区。
- 使用 owner-data 结果列表，支持组展开、组/文件选择、Explorer 风格预览、列显示、扫描统计，以及暂停、继续和停止。
- 只把用户明确选择的文件移入 Windows 回收站，绝不静默退化为永久删除。
- 清理前重新检查文件身份，写入逐文件 UTF-8 JSONL 审计记录，并且只有成功移入回收站后才从结果列表移除行。
- 限制候选元数据的内存占用；过大的同尺寸组会写入当前会话专用的临时存储。

## 要求与安全范围

- Windows x64。
- Everything 1.5 或更高版本，已安装并在后台运行，且与 EveryTwins 使用相同的 Windows 用户账户和权限级别。
- 正常扫描范围是受支持的本地 NTFS/ReFS 卷上的已索引普通文件。重解析点、不支持的卷、无效结果和不在所选范围内的候选会被跳过并计数。

EveryTwins 把 Everything 返回的结果视为候选，而不是相等证明。文件大小相同、文件名相同或采样哈希相同，都不能单独证明两个文件内容完全一致。实际读取内容以及最终显示的结果，取决于用户选择的验证方式。

GUI 的“预计释放”表示当前勾选文件的逻辑大小。清理审计中可以记录物理分配和硬链接信息，但主界面不会把它们显示成有保证的磁盘可用空间。

## 安装与首次运行

### 便携包

打包形式是便携式 x64 ZIP，包含：

- `everytwins_gui.exe`；
- `everytwins_cli.exe`；
- `LICENSE`、`README.md`、`README.zh-CN.md`、`TESTING.md` 和
  `THIRD_PARTY_NOTICES.md`；以及
- 运行和审计所需的第三方许可证文本与 Everything SDK 变更记录。

ZIP 不包含 Everything 1.5。启动扫描前，请先单独安装并运行 Everything 1.5。运行 `everytwins_gui.exe` 即可打开图形界面。

### 从源码构建

项目提供的 PowerShell 构建入口会创建 x64 Visual Studio 构建目录，并构建指定配置：

```powershell
.\scripts\Invoke-Build.ps1 -Configuration Release
```

构建完成后，GUI 和 CLI 位于：

```powershell
.\out\build\vs2022-x64\Release\everytwins_gui.exe
.\out\build\vs2022-x64\Release\everytwins_cli.exe
```

如果要在当前 PowerShell 中交互执行 CMake 命令，请先加载项目提供的 MSVC/CMake 环境：

```powershell
. .\scripts\Enter-BuildEnv.ps1
cmake --preset vs2022-x64
cmake --build --preset build-release
```

构建需要带有 C++ 和 CMake 组件的 Visual Studio 2022 Build Tools，或者其他兼容的 MSVC 工具链与 CMake 3.21 或更高版本。

## 如何选择扫描选项

合适的设置取决于目标是快速盘点、快速获得候选，还是得到经过内容确认的清理结果。

| 选项 | 它改变什么 | 什么时候选择 |
| --- | --- | --- |
| **扫描范围** | 同时限制 Everything 查询和程序收到结果后的第二次范围检查。 | 需要大范围盘点时选择**全部已索引的文件**；需要聚焦时选择**单个文件夹**；需要多个根目录时选择**自定义包含/排除**规则。 |
| **最小大小** | 在分组和验证前排除更小的文件。GUI 提供 1 MiB、10 MiB、100 MiB、1 GiB 和不限。 | 关注有意义的空间回收，或索引范围过大时使用更大的值；只有明确需要时才选择不限。 |
| **扫描顺序** | 决定先验证哪些大小组，而不只是改变最终显示顺序。 | 选择**从大到小**优先处理潜在空间回收量；选择**从小到大**更快处理小文件。 |
| **仅同名** | 在内容验证前按不区分大小写的文件名进行分区。 | 只有在预期重复文件应当保持相同文件名时启用；它不会把同名文件直接判定为相等。 |
| **验证方式** | 决定读取多少文件内容，以及组最终显示为什么类型。 | 参见下面的验证方式表。GUI 默认使用完整哈希。 |

### 验证方式

| 模式 | 行为 | 适合场景 | 代价或限制 |
| --- | --- | --- | --- |
| **仅元数据** | 不打开文件内容，只显示同尺寸候选。 | 检查 Everything 连接、范围、顺序和候选规模。 | 最快，但不是内容相等结果。 |
| **采样哈希** | 小文件完整读取并计算 BLAKE3；大文件读取五个有界窗口。大文件匹配仍显示为采样候选。 | 先快速缩小大范围搜索，再人工复核。 | I/O 远少于完整验证，但大文件匹配尚未完成内容确认。 |
| **完整哈希** | 小文件计算完整 BLAKE3-256；大文件先采样，只有采样匹配者才继续完整哈希。 | 通常用于获得经过内容确认的重复组。 | 比采样读取更多数据，且它通过密码学摘要确认，不是逐字节证明。 |
| **全字节比对** | 小文件直接比较；大文件先采样，采样匹配后再逐字节比较。 | 任务更重视精确字节相等而不是吞吐量时使用。 | I/O 成本最高；GUI 提供，CLI 不提供。 |

### 实用预设

- **快速盘点：** 尽量缩小范围，选择正数最小大小、从大到小和仅元数据。不要把输出解释为已确认重复。
- **快速候选复核：** 选择目标文件夹，设置合适的最小大小，使用从大到小和采样哈希；在决定下一步前检查结果和确认方式。
- **内容确认后的清理：** 使用尽可能窄的范围，选择完整 BLAKE3，并在勾选前检查结果组；如果哈希确认对任务还不够，再在 GUI 中使用全字节比对。

## 使用 GUI

1. 以与 EveryTwins 相同的账户和权限级别启动 Everything 1.5。
2. 启动 `everytwins_gui.exe`。
3. 选择扫描范围。单文件夹路径只保存在当前进程中；自定义范围编辑器每行保存一个包含或排除目录，同样只保存在内存中。
4. 设置最小大小、扫描顺序、文件名选项和验证方式。
5. 选择“开始扫描”。后台运行期间，结果组会持续加入列表。“暂停”会在安全读取边界生效；“停止”会请求取消并清理当前会话。
6. 双击组展开查看单个文件。可以选择整个组或单个路径，然后查看确认方式列、预览窗格和状态栏统计。
7. 使用“扫描统计”查看候选/跳过数量、组进度、采样/完整哈希活动、字节比对活动、已确认组和最近可恢复的单文件错误。

结果列表还支持系统文件右键菜单、用 Windows 默认程序打开文件、定位其所在文件夹、右键列显示菜单，以及带 Shell 缩略图和基本文件属性的 Explorer 风格预览窗格。

## 清理行为

清理操作始终需要用户明确执行：

1. 检查结果组后，选择“清理勾选文件”。
2. 每组必须至少保留一个未勾选路径。选择整个组时，除确定保留路径外的所有路径都会被勾选；确定保留路径是按字典序最小的路径。逐个选择时也遵守同一规则。
3. GUI 会针对整个批次显示一次确认提示。
4. 每次调用 Shell 前，EveryTwins 会检查目标文件和保留文件仍是普通文件，并确认记录的文件身份仍有效。完整哈希组会重新计算目标哈希；全字节组会再次比较目标文件。
5. 仅元数据或采样哈希候选只有在用户明确接受该选择后才能清理。此路径只检查当前普通文件身份，不声称内容相等，并在审计记录中写入 `userConfirmedCandidate:true`。
6. 操作通过 Windows Shell 的 `FOFX_RECYCLEONDELETE` 执行。如果无法确认回收站操作或审计准备成功，程序不会永久删除文件。
7. 成功处理的项目会从结果列表移除；失败或取消的项目会保留，并在“清理记录”窗口显示逐文件结果。完整 UTF-8 JSONL 审计默认保存到 `%LOCALAPPDATA%\EveryTwins\audit\recycle-bin.jsonl` 下。

主窗口只保留最近的清理记录供快速查看；JSONL 审计才是持久记录。

## CLI 使用方法

CLI 是候选分组和内容验证工具。它不会删除文件，也不会递归扫描目录。

### 命令行选项

| 选项 | 含义 |
| --- | --- |
| `--min-size <value>` | 最小文件大小。支持字节、`KiB`、`MiB`、`GiB` 或 `TiB`；默认 1 MiB。 |
| `--include <directory>` | 添加包含目录，可重复指定。 |
| `--exclude <directory>` | 添加排除目录，可重复指定。 |
| `--ascending` | 先枚举和验证较小的大小组；不指定时先处理较大的组。 |
| `--limit <count>` | 输出指定数量的大小组后停止，适合有界冒烟检查。 |
| `--max-group-entries <count>` | 单个组最多保留在内存中的元数据条目数，默认 4096；过大组使用临时元数据存储。 |
| `--sample-only` | 在采样验证后停止；大文件匹配会作为采样候选报告，不会继续完整哈希。 |
| `--metadata-only` | 跳过所有候选内容读取，只输出元数据分组。 |
| `--help` | 输出内置帮助。 |

### 示例

仅元数据发现：

```powershell
.\out\build\vs2022-x64\Release\everytwins_cli.exe `
  --metadata-only `
  --min-size 1GiB `
  --limit 20 `
  --include D:\Example\Photos
```

快速采样候选搜索：

```powershell
.\out\build\vs2022-x64\Release\everytwins_cli.exe `
  --sample-only `
  --min-size 100MiB `
  --ascending `
  --include D:\Example\Photos `
  --exclude D:\Example\Photos\Cache
```

默认完整哈希验证，并限制单组内存元数据：

```powershell
.\out\build\vs2022-x64\Release\everytwins_cli.exe `
  --min-size 100MiB `
  --max-group-entries 4096 `
  --include D:\Example\Photos
```

CLI 没有全字节比对模式；如果最终验证阶段必须直接比较字节，请使用 GUI。

## 技术原理

```mermaid
flowchart LR
    A[Everything 1.5 索引] --> B[SDK3 分页查询]
    B --> C[范围与文件类型复核]
    C --> D[流式大小分组]
    D --> E[按选择执行验证]
    E --> F[Win32 增量界面]
    F --> G[用户明确选择]
    G --> H[清理前检查与审计]
    H --> I[Shell 回收站]
```

### 候选发现

客户端通过官方 Everything SDK3 命名管道连接。它把最小大小和目录谓词组成完整查询，再使用 `dupe:size-ascending` 或 `dupe:size-descending` 请求相应优先级。客户端通过有界 viewport 读取结果，并验证 Everything 返回的排序元数据；每个候选返回后还会重新应用精确的包含/排除边界，因此 `D:\Photo` 不会误匹配 `D:\Photos`。

每个候选都会经过普通文件和支持卷规则检查。重解析点和不支持的结果会被跳过。如果查询快照或返回顺序不一致，会报告错误，而不是静默混合不兼容的结果页。

### 流式分组与内存边界

候选按大小顺序到达。分组阶段只保留当前大小组，在大小变化时立即输出；只有一个文件的组会被丢弃。一个组通常只在内存中保留有界元数据；当条目数超过 `max-group-entries` 时，元数据会写入当前会话专用的临时 spool 目录，再通过同一个组接口读回。会话结束后 spool 会删除，不是面向用户的数据库。

### 验证流水线

第一阶段内容读取会先识别存储设备，并选择完整读取阈值：无寻道惩罚的本地存储为 4 MiB，有寻道惩罚的本地存储或未知存储为 32 MiB，网络存储为 64 MiB。

- 不超过阈值的文件会完整读取一次并计算 BLAKE3-256。
- 更大的文件读取五个 64 KiB 窗口：开头、四分之一处、中间、四分之三处和结尾。
- 采样哈希包含策略/类型、文件大小以及每个窗口的偏移和长度，因此采样结果与完整文件哈希相互区分。
- 完整哈希验证使用有界缓冲区流式读取整个文件，并复用小文件第一阶段已经得到的完整摘要，避免第二次读取。
- 全字节比对使用有界缓冲区比较候选文件和保留文件；大文件仍会先经过采样筛选。
- 在读取前后，程序会在同一个打开的句柄上检查文件大小、修改时间、卷序列号和 File ID。文件发生变化或被替换时，不会把它当作原扫描结果接受。

### GUI 与后台 worker 分离

`ScanSession` 负责后台的 Everything 查询、分组和验证流水线。`std::jthread` 执行阻塞工作，Win32 窗口只消费不可变事件。扫描事件进入有界队列，再按小批次排空，使 owner-data 结果列表在结果持续到达时仍保持响应。

预览加载和清理分别使用独立 worker。窗口过程不会直接调用 Everything、读取文件内容、比较字节、调用 Shell 或写入审计记录。

### 清理与物理空间统计

清理是独立的逐文件 worker。调用 Shell 回收站前，会立即重新检查保留文件和目标文件。清理审计记录验证方式、文件身份、结果状态、错误信息，以及在可用时记录逻辑/物理预计值。

物理预计值使用卷序列号、128 位 File ID、链接数和分配大小计算。只有当一次选择会移除某个物理文件的最后一个硬链接时，该物理文件才会计入可回收分配空间。主界面有意显示逻辑勾选大小，从而把选中文件大小与预计物理释放区分开。

## 测试

自动化核心测试使用可丢弃 fixture 和注入的候选来源，不会枚举个人 Everything 索引。测试覆盖大小顺序、范围边界、过大组 spool、BLAKE3 向量与取消、身份变化、GUI 四种验证流水线、`ScanSession` 生命周期、清理前置检查、JSONL 序列化、物理硬链接统计，以及清理选择/批处理 seam。

配置并运行测试：

```powershell
. .\scripts\Enter-BuildEnv.ps1
ctest --test-dir .\out\build\vs2022-x64 -C Debug --output-on-failure
```

如需复用 GUI 冒烟测试，请准备一个只含测试文件的可丢弃目录，然后运行：

```powershell
.\scripts\Invoke-GuiSmokeTest.ps1 `
  -TestRoot "$env:TEMP\EveryTwins-Test" `
  -SelectFirstGroup `
  -ExpandFirstGroup
```

可选的清理路径会执行破坏性操作，只能对隔离的可丢弃目录使用：

```powershell
.\scripts\Invoke-GuiSmokeTest.ps1 `
  -TestRoot "$env:TEMP\EveryTwins-Test" `
  -ExerciseCleanup `
  -ConfirmRecycleBinCleanup
```

完整验证边界，以及实时 Everything 查询和回收站测试的明确安全要求，见 [TESTING.md](TESTING.md)。

## 打包与第三方声明

从 Release 构建生成便携 ZIP：

```powershell
. .\scripts\Enter-BuildEnv.ps1
.\scripts\Invoke-Build.ps1 -Configuration Release
Push-Location .\out\build\vs2022-x64
cpack --config .\CPackConfig.cmake -C Release
Pop-Location
```

输出文件是 `out/build/vs2022-x64/EveryTwins-0.1.0-win-x64.zip`。包中不包含 Everything 可执行文件或 SDK DLL：官方 SDK3 客户端会编译进 EveryTwins，而 Everything 1.5 程序仍是单独安装的前置条件。

Everything SDK3 和 BLAKE3 的许可证信息见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。项目使用 GNU GPL v3，见 [LICENSE](LICENSE)。

## 当前限制

- 必须使用 Everything 1.5；没有 Everything 1.4 fallback，也不会递归发现文件系统。
- 实际验证优先级只支持按大小升序和降序；路径和文件名不是 GUI 的扫描顺序选项。
- CLI 支持仅元数据、仅采样和完整哈希流程；全字节比对模式明确只在 GUI 中提供。
- 没有持久化哈希缓存。
- 主界面报告逻辑勾选大小；详细物理空间统计保留给清理/审计计算，不作为磁盘空间保证显示。
- 程序启动时会根据 Windows 用户界面语言自动选择文案：中文系统使用简体中文，其他语言使用英文；修改系统语言后需要重新启动程序。

## 许可证

EveryTwins 使用 GNU General Public License v3 发布。详情见 [LICENSE](LICENSE) 和 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。
