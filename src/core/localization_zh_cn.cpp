#include "everytwins/localization.h"

namespace everytwins {
namespace {

// Keep all Simplified Chinese copy in this file.  The identifiers are the
// translation contract; edit the right-hand side without changing callers.
#define EVERYTWINS_ZH_TEXTS(X) \
    X(AppTitle, L"EveryTwins") \
    X(Unknown, L"未知") \
    X(DriveSeparator, L"、") \
    X(GuiUnitBytes, L"B") \
    X(GuiUnitKib, L"KiB") \
    X(GuiUnitMib, L"MiB") \
    X(GuiUnitGib, L"GiB") \
    X(GuiUnitTib, L"TiB") \
    X(GuiColumnName, L"文件名") \
    X(GuiColumnPath, L"路径") \
    X(GuiColumnFileSize, L"文件大小") \
    X(GuiColumnCopies, L"副本") \
    X(GuiColumnLogicalDuplicate, L"重复数据") \
    X(GuiColumnVerification, L"确认方式") \
    X(GuiColumnResult, L"结果") \
    X(GuiColumnDetails, L"详情") \
    X(GuiRangeEditorTitle, L"编辑扫描范围") \
    X(GuiIncludeDirectory, L"包含目录") \
    X(GuiExcludeDirectory, L"排除目录") \
    X(GuiAdd, L"添加…") \
    X(GuiRemove, L"移除") \
    X(GuiOk, L"确定") \
    X(GuiCancel, L"取消") \
    X(GuiIncludeFolderDialogTitle, L"选择要包含的文件夹") \
    X(GuiExcludeFolderDialogTitle, L"选择要排除的文件夹") \
    X(GuiDiagnosticsTitle, L"扫描统计与错误") \
    X(GuiDiagnosticsSummaryLabel, L"本次扫描统计") \
    X(GuiDiagnosticsErrorLabelTemplate, L"错误（保留最近 {0} 项）") \
    X(GuiClose, L"关闭") \
    X(GuiNoSingleFileErrors, L"本次没有记录到单文件错误。") \
    X(GuiDiagnosticsCandidatesTemplate, L"候选：Everything {0} 项；可验证 {1} 项；跳过 {2} 项") \
    X(GuiDiagnosticsSkippedTemplate, L"跳过明细：范围 {0}，根结果 {1}，重解析点 {2}，不支持卷 {3}，无效结果 {4}") \
    X(GuiDiagnosticsGroupsTemplate, L"候选组：已开始 {0}，已检查 {1}") \
    X(GuiDiagnosticsSampleTemplate, L"采样哈希：{0} 个文件，读取 {1}，失败 {2}，淘汰 {3}") \
    X(GuiDiagnosticsFullHashTemplate, L"完整哈希：计算 {0}，复用 {1}，读取 {2}，失败 {3}") \
    X(GuiDiagnosticsByteComparisonTemplate, L"全字节比对：{0} 次，读取 {1}，失败 {2}，不匹配 {3}") \
    X(GuiDiagnosticsConfirmedTemplate, L"确认：{0} 组 / {1} 个文件；重复数据 {2}") \
    X(GuiSessionErrorTemplate, L"会话：{0}") \
    X(GuiPathErrorTemplate, L"{0} — {1}") \
    X(GuiCleanupSelectionTitle, L"清理重复文件") \
    X(GuiCleanupSelectionInstruction, L"勾选要移至回收站的文件；至少保留一个未勾选文件。每项在移动前按当前验证方式检查。") \
    X(GuiMoveToRecycleBin, L"移至回收站…") \
    X(GuiColumnMoveToRecycleBin, L"勾选后移至回收站") \
    X(GuiVerificationInfoUnavailable, L"无法读取确认信息。") \
    X(GuiVerificationMetadataInfo, L"确认方式：仅元数据；移动前按本次选择执行文件检查。") \
    X(GuiVerificationSampleInfo, L"确认方式：采样哈希；移动前按本次选择执行文件检查。") \
    X(GuiVerificationFullInfo, L"确认方式：完整哈希；移动前将重新计算目标文件的完整哈希。") \
    X(GuiVerificationByteInfo, L"确认方式：全字节比对；移动前将重新执行目标文件与保留文件的全字节比对。") \
    X(GuiVerificationScanInfo, L"确认方式：按本次扫描选择执行。") \
    X(GuiCleanupGroupNoPath, L"该结果组不具备清理所需的路径信息。") \
    X(GuiCleanupNoSelection, L"请勾选至少一个要移至回收站的文件，并保留至少一个未勾选文件。") \
    X(GuiCleanupRequestBuildFailed, L"无法为该选择建立安全的回收站清理请求。") \
    X(GuiCleanupConfirmationTemplate, L"将把 {0} 个勾选文件移至回收站。\n\n清理前会按本次扫描选择的验证方式执行相应检查。\n\n不满足回收站语义的项目都会保留。\n\n继续吗？") \
    X(GuiCleanupConfirmationTitle, L"确认移至回收站") \
    X(GuiCleanupStatusMoved, L"已移至回收站") \
    X(GuiCleanupStatusReady, L"可移至回收站") \
    X(GuiCleanupStatusInvalidRequest, L"无效清理请求") \
    X(GuiCleanupStatusUnconfirmed, L"未完成内容确认") \
    X(GuiCleanupStatusUnavailable, L"文件不可用") \
    X(GuiCleanupStatusAccessDenied, L"访问被拒绝") \
    X(GuiCleanupStatusUnsupported, L"不支持的文件或卷") \
    X(GuiCleanupStatusChanged, L"确认后已变化") \
    X(GuiCleanupStatusMismatch, L"重新验证不匹配") \
    X(GuiCleanupStatusCancelled, L"已取消") \
    X(GuiCleanupStatusRecycleUnavailable, L"回收站不可用") \
    X(GuiCleanupStatusShellFailed, L"Shell 回收站操作失败") \
    X(GuiCleanupStatusAuditFailed, L"审计写入失败") \
    X(GuiCleanupStatusIoFailed, L"文件 I/O 失败") \
    X(GuiCleanupStatusIncomplete, L"回收站状态不完整") \
    X(GuiCleanupStatusUnknown, L"未知结果") \
    X(GuiCleanupHistoryTitle, L"清理记录") \
    X(GuiHistoryAuditWritten, L"已写入审计记录。") \
    X(GuiHistoryNoFurtherError, L"未提供进一步的错误信息。") \
    X(GuiHistoryPhysicalEstimate, L" 物理预计：") \
    X(GuiHistoryIdentityIncomplete, L"未完成身份确认。") \
    X(GuiHistoryAfterSuccessTemplate, L"{0} → {1}（成功后）。") \
    X(GuiHistoryNotDeducted, L" 本项未成功移入回收站，预计值未实际扣除。") \
    X(GuiScopeLabel, L"扫描范围") \
    X(GuiScopeAllIndexed, L"全部已索引的文件") \
    X(GuiScopeSingleFolder, L"指定单个文件夹") \
    X(GuiScopeCustom, L"自定义包含/排除范围") \
    X(GuiBrowse, L"浏览…") \
    X(GuiEditRange, L"编辑范围…") \
    X(GuiMinimumSizeLabel, L"最小大小") \
    X(GuiMinimumSize1MiB, L"1 MiB") \
    X(GuiMinimumSize10MiB, L"10 MiB") \
    X(GuiMinimumSize100MiB, L"100 MiB") \
    X(GuiMinimumSize1GiB, L"1 GiB") \
    X(GuiUnlimited, L"不限") \
    X(GuiScanOrderLabel, L"扫描顺序") \
    X(GuiOrderDescending, L"文件大小：从大到小") \
    X(GuiOrderAscending, L"文件大小：从小到大") \
    X(GuiVerificationLabel, L"验证方式") \
    X(GuiVerificationMetadataOption, L"仅元数据（不推荐，准确度低）") \
    X(GuiVerificationSampleOption, L"采样哈希（快，建议人工确认）") \
    X(GuiVerificationFullOption, L"完整哈希（慢，准确度高）") \
    X(GuiVerificationByteOption, L"全字节比对（不推荐，耗时长）") \
    X(GuiMatchFileName, L"仅同名") \
    X(GuiPreviewNameNone, L"文件名：未选择文件") \
    X(GuiPreviewNameLoading, L"文件名：正在加载…") \
    X(GuiPreviewNamePrefix, L"文件名：") \
    X(GuiPreviewTypePrefix, L"类型：") \
    X(GuiPreviewSizePrefix, L"大小：") \
    X(GuiPreviewLocationPrefix, L"位置：") \
    X(GuiPreviewCreatedPrefix, L"创建日期：") \
    X(GuiPreviewModifiedPrefix, L"修改日期：") \
    X(GuiPreviewFileType, L"文件") \
    X(GuiLogicalMetricInitial, L"重复数据：0 B") \
    X(GuiReclaimableMetricInitial, L"预计释放：0 B") \
    X(GuiSelectedMetricNone, L"当前选择：没有待回收项") \
    X(GuiReady, L"就绪") \
    X(GuiMenuStart, L"开始扫描") \
    X(GuiMenuPause, L"暂停") \
    X(GuiMenuStop, L"停止") \
    X(GuiMenuDiagnostics, L"扫描统计…") \
    X(GuiMenuCleanupChecked, L"清理勾选文件") \
    X(GuiMenuCleanupHistory, L"清理记录…") \
    X(GuiMenuAbout, L"关于 EveryTwins") \
    X(GuiMenuHelp, L"帮助") \
    X(GuiAboutText, L"EveryTwins 使用 Everything 1.5 提供候选元数据，并只对候选进行内容验证。\n\n验证方式可选择元数据、采样哈希、完整哈希或全字节比对。") \
    X(GuiOpenDefaultFailedTemplate, L"无法用系统默认方式打开文件：{0}") \
    X(GuiLocatePathFailedTemplate, L"无法定位文件所在路径：{0}") \
    X(GuiOpenFolderFailedTemplate, L"无法打开文件所在路径：{0}") \
    X(GuiOpenContextMenuInitFailedTemplate, L"无法初始化系统右键菜单：{0}") \
    X(GuiOpenContextMenuObjectFailedTemplate, L"无法定位系统右键菜单对象：{0}") \
    X(GuiLocateParentFailedTemplate, L"无法定位文件所在目录：{0}") \
    X(GuiContextMenuUnavailableTemplate, L"系统未提供该文件的右键菜单：{0}") \
    X(GuiContextMenuCreateFailedTemplate, L"无法创建系统右键菜单：{0}") \
    X(GuiContextMenuOpenPath, L"打开路径") \
    X(GuiResultFile, L"文件") \
    X(GuiResultGroupFiles, L"组内文件") \
    X(GuiResultCandidateMetadata, L"同尺寸候选（未读取）") \
    X(GuiResultCandidateSample, L"采样哈希候选（未确认）") \
    X(GuiResultConfirmedFull, L"完整哈希已确认") \
    X(GuiResultConfirmedByte, L"全字节比对已确认") \
    X(GuiSelectionConstraint, L"每组至少必须保留一个未勾选文件；请先取消勾选其他文件。") \
    X(GuiCleanupAlreadyRunningStatus, L"正在执行回收站清理；请等待当前清理完成。") \
    X(GuiBatchNoSelection, L"请先勾选至少一个要移至回收站的文件。每组必须保留一个未勾选文件。") \
    X(GuiBatchConfirmationTemplate, L"将把 {0} 个勾选文件移至回收站。\n\n清理前会按本次扫描选择的验证方式执行相应检查。\n\n每组会保留一个未勾选文件。继续吗？") \
    X(GuiBatchConfirmationTitle, L"确认批量移至回收站") \
    X(GuiCleanupResultsCreateFailed, L"无法创建清理记录窗口。") \
    X(GuiCleanupAlreadyRunning, L"已有回收站清理正在进行。") \
    X(GuiCleanupPlanIncomplete, L"所选清理计划不完整，未执行任何操作。") \
    X(GuiCleanupPlanFailed, L"有项目未通过安全清理计划检查，未执行任何操作。") \
    X(GuiCleanupAuditPrepareFailed, L"无法准备回收站审计日志；未移动文件。") \
    X(GuiCleanupStartingTemplate, L"正在进行清理前检查并移至回收站：0 / {0}") \
    X(GuiCleanupRunningTemplate, L"正在清理：已处理 0 / {0} 项（列表保留最近 512 项；完整审计在本机 JSONL）。") \
    X(GuiCleanupFinishedAuditTemplate, L"回收站清理完成：已处理 {0} / {1} 项。请参阅本机审计日志了解每项结果。") \
    X(GuiCleanupFinishedTemplate, L"清理完成：已处理 {0} / {1} 项（列表保留最近 512 项；完整审计在本机 JSONL）。") \
    X(GuiCleanupItemMovedTemplate, L"已移至回收站（{0} / {1}）：{2}") \
    X(GuiCleanupItemIncomplete, L"未完成回收站移动。") \
    X(GuiCleanupItemFailedTemplate, L"未移动（{0} / {1}）：{2} — {3}") \
    X(GuiCleanupRunningUpdateTemplate, L"正在清理：已处理 {0} / {1} 项（列表保留最近 512 项；完整审计在本机 JSONL）。") \
    X(GuiReclaimableMetricTemplate, L"预计释放：{0}") \
    X(GuiSelectedMetricCountTemplate, L"当前选择：{0} 个文件") \
    X(GuiScopeCustomSummaryTemplate, L"包含 {0} 个目录；排除 {1} 个目录") \
    X(GuiRangeEditorCreateFailed, L"无法创建范围编辑窗口。") \
    X(GuiDiagnosticsCreateFailed, L"无法创建扫描统计窗口。") \
    X(GuiDiagnosticFallback, L"未提供进一步的错误信息。") \
    X(GuiBrowseTitle, L"选择要包含的文件夹") \
    X(GuiMinimumSizeInvalid, L"最小大小格式无效。请使用例如 10 MiB、1 GiB 或“不限”。") \
    X(GuiChooseIncludeFolder, L"请选择要包含的文件夹。") \
    X(GuiCustomScopeEmpty, L"请先在“编辑范围…”中添加至少一个包含或排除目录。") \
    X(GuiSessionStartFailed, L"无法启动扫描会话。") \
    X(GuiConnecting, L"正在连接 Everything 并获取候选文件…") \
    X(GuiResuming, L"正在继续扫描…") \
    X(GuiPausePending, L"将在当前安全读取边界暂停…") \
    X(GuiStopping, L"正在停止扫描…") \
    X(GuiScanning, L"正在扫描…") \
    X(GuiPaused, L"已暂停") \
    X(GuiScanCompleted, L"扫描完成") \
    X(GuiScanStopped, L"扫描已停止") \
    X(GuiScanFailed, L"扫描失败") \
    X(GuiLogicalMetricTemplate, L"重复数据：{0}（{1} 组，{2} 个文件）") \
    X(GuiMenuResume, L"继续") \
    X(GuiCompactScanning, L"扫描中…") \
    X(GuiStatusValidatingPrefix, L"正在验证：") \
    X(GuiStatusConnectingPrefix, L"正在连接") \
    X(GuiStatusResumingPrefix, L"正在继续") \
    X(GuiStatusPausingPrefix, L"将在当前") \
    X(GuiStatusSelected, L"已选") \
    X(GuiStatusGroupsTemplate, L"组 {0}/{1}") \
    X(GuiStatusFilesTemplate, L"文件 {0}/{1}") \
    X(GuiStatusVolumeTemplate, L"体积 {0}/{1}") \
    X(GuiStatusCompactTemplate, L"{0}  |  {1}  {2}  {3}  {4}") \
    X(GuiCleanupHistoryInitial, L"本会话尚未执行回收站清理。") \
    X(GuiMainWindowCreateFailed, L"无法创建 EveryTwins 主窗口。") \
    X(GuiVolumeTemplate, L"卷 {0}") \
    X(CoreWin32AccessDeniedTemplate, L"访问被拒绝，{0}。Win32 错误 {1}。") \
    X(CoreWin32UnavailableTemplate, L"文件不可用，{0}。Win32 错误 {1}。") \
    X(CoreWin32IoTemplate, L"I/O 失败，{0}。Win32 错误 {1}。") \
    X(CoreCandidateDirectoryTemplate, L"候选项是目录或重解析点，{0}。") \
    X(CoreByteChangedIndexed, L"候选项自 Everything 建立索引后已更改或被替换。") \
    X(CoreByteChangedAfterFullHash, L"候选项自完整哈希验证后已更改或被替换。") \
    X(CoreByteInvalidOptions, L"全字节比对选项或候选路径无效。") \
    X(CoreByteCancelled, L"全字节比对已取消。") \
    X(CoreByteAllocateBuffers, L"无法分配全字节比对缓冲区。") \
    X(CoreByteCancelledByProgress, L"进度回调取消了全字节比对。") \
    X(CoreByteEndedOrChanged, L"候选项在全字节比对期间提前结束或发生变化。") \
    X(CoreByteChangedDuring, L"候选项在全字节比对期间发生变化。") \
    X(CoreByteOpenFirst, L"打开第一个候选文件") \
    X(CoreByteOpenSecond, L"打开第二个候选文件") \
    X(CoreByteReadFirstIdentity, L"读取第一个候选文件的身份") \
    X(CoreByteReadSecondIdentity, L"读取第二个候选文件的身份") \
    X(CoreByteReadFirst, L"读取第一个候选文件") \
    X(CoreByteReadSecond, L"读取第二个候选文件") \
    X(CoreByteRecheckFirstIdentity, L"重新检查第一个候选文件的身份") \
    X(CoreByteRecheckSecondIdentity, L"重新检查第二个候选文件的身份") \
    X(CoreFullInvalidOptions, L"完整哈希选项或候选路径无效。") \
    X(CoreFullCancelled, L"完整哈希已取消。") \
    X(CoreFullChangedBeforeHash, L"候选项在完整哈希开始前大小已变化。") \
    X(CoreFullModifiedBeforeHash, L"候选项在完整哈希开始前修改时间已变化。") \
    X(CoreFullAllocateBuffer, L"无法分配完整哈希缓冲区。") \
    X(CoreFullCancelledByProgress, L"进度回调取消了完整哈希。") \
    X(CoreFullEnded, L"候选项在完整哈希完成前结束。") \
    X(CoreFullChangedDuring, L"候选项在完整哈希期间发生变化。") \
    X(CoreFullOpenCandidate, L"打开候选文件进行完整哈希") \
    X(CoreFullReadIdentity, L"读取候选文件身份进行完整哈希") \
    X(CoreFullReadCandidate, L"读取候选文件进行完整哈希") \
    X(CoreFullRecheckIdentity, L"完整哈希后重新检查候选文件身份") \
    X(CoreSampleCancelled, L"采样哈希已取消。") \
    X(CoreSampleOffsetTooLarge, L"采样偏移量过大，无法用于 Windows 文件 I/O。") \
    X(CoreSampleEnded, L"候选项在采样读取前结束。") \
    X(CoreSampleInvalidOptions, L"采样哈希选项或候选路径无效。") \
    X(CoreSampleThresholdInvalid, L"完整读取阈值必须能容纳五个采样窗口。") \
    X(CoreSampleAllocateBuffer, L"无法分配采样缓冲区。") \
    X(CoreSampleOpenCandidate, L"打开候选文件进行采样") \
    X(CoreSampleReadIdentity, L"读取候选文件身份进行采样") \
    X(CoreSampleSeekRegion, L"定位采样区域") \
    X(CoreSampleReadRegion, L"读取采样区域") \
    X(CoreSampleRecheckIdentity, L"采样后重新检查候选文件身份") \
    X(CoreSampleChangedDuring, L"候选项在采样期间发生变化。") \
    X(CoreSdkNoError, L"SDK 未报告错误。") \
    X(CoreSdkOutOfMemory, L"Everything 1.5 SDK 无法分配内存。") \
    X(CoreSdkNotFound, L"未找到 Everything 1.5 IPC 命名管道服务器。") \
    X(CoreSdkDisconnected, L"Everything 1.5 IPC 连接已断开。") \
    X(CoreSdkInvalidParameter, L"Everything 1.5 SDK 收到无效参数。") \
    X(CoreSdkRejected, L"Everything 1.5 服务器拒绝了请求。") \
    X(CoreSdkCancelled, L"Everything 1.5 请求已取消。") \
    X(CoreSdkInternalError, L"Everything 1.5 服务器报告内部错误。") \
    X(CoreSdkInvalidResponse, L"Everything 1.5 服务器返回了无效响应。") \
    X(CoreSdkErrorTemplate, L"Everything 1.5 SDK 返回错误 {0}。") \
    X(CoreEverythingSearchText, L"搜索文本") \
    X(CoreEverythingSizeSort, L"大小排序") \
    X(CoreEverythingPathProperty, L"路径属性") \
    X(CoreEverythingNameProperty, L"名称属性") \
    X(CoreEverythingSizeProperty, L"大小属性") \
    X(CoreEverythingModifiedProperty, L"修改时间属性") \
    X(CoreEverythingAttributesProperty, L"属性字段") \
    X(CoreEverythingNoResultList, L"没有结果列表") \
    X(CoreEverythingNoSort, L"没有排序设置") \
    X(CoreEverythingPropertySortTemplate, L"属性 {0} {1}") \
    X(CoreEverythingAscending, L"升序") \
    X(CoreEverythingDescending, L"降序") \
    X(CoreEverythingAccessDeniedTemplate, L"访问 Everything 1.5 命名管道实例“{0}”被拒绝。{1}") \
    X(CoreEverythingDefaultInstance, L"默认实例") \
    X(CoreEverythingAttemptedDefaultInstances, L"已尝试默认实例和 1.5a 实例。") \
    X(CoreEverythingAttemptedConfiguredInstances, L"已尝试配置的 Everything 实例名称。") \
    X(CoreEverythingSameUserHint, L"请确保 Everything 与 EveryTwins 在同一 Windows 用户账户和权限级别下运行。") \
    X(CoreEverythingVersionRequiredTemplate, L"需要 Everything 1.5 或更高版本；检测到 {0}。") \
    X(CoreEverythingCallbackRequired, L"必须提供候选回调。") \
    X(CoreEverythingDisconnected, L"Everything 1.5 IPC 客户端已断开连接。") \
    X(CoreEverythingConfigureFailedTemplate, L"配置 Everything 搜索请求失败，失败步骤：{0}：{1}") \
    X(CoreEverythingExecuteFailedTemplate, L"执行 Everything 搜索请求失败：{0}") \
    X(CoreEverythingUnexpectedSortTemplate, L"Everything 返回了意外的结果排序；期望 Size {0}，实际为 {1}。") \
    X(CoreEverythingSnapshotChanged, L"Everything 在分页读取期间更改了候选结果列表；请重新扫描以获取新快照。") \
    X(CoreEverythingEmptyViewport, L"Everything 在快照完成前返回了空的候选视图。") \
    X(CoreGroupingEmptyPath, L"无法应用空路径或过长的候选路径。") \
    X(CoreGroupingWriteMetadataFailed, L"无法将候选元数据写入临时存储。") \
    X(CoreGroupingWritePathFailed, L"无法将候选路径写入临时存储。") \
    X(CoreGroupingUnexpectedEnd, L"临时组元数据意外结束。") \
    X(CoreGroupingInvalidRecord, L"临时组元数据包含无效记录。") \
    X(CoreGroupingTruncatedPath, L"临时组元数据包含被截断的路径。") \
    X(CoreGroupingTempDirectoryUnavailable, L"Windows 临时目录不可用。") \
    X(CoreGroupingCreateTempDirectoryFailed, L"无法创建 EveryTwins 临时存储目录。") \
    X(CoreGroupingCreateSessionDirectoryFailed, L"无法创建会话临时存储目录。") \
    X(CoreGroupingUniqueDirectoryFailed, L"无法分配唯一的会话临时存储目录。") \
    X(CoreGroupingOpenFileFailed, L"无法打开临时大小组文件。") \
    X(CoreGroupingInitializeFileFailed, L"无法初始化临时大小组文件。") \
    X(CoreGroupingNotWritable, L"临时大小组文件不可写。") \
    X(CoreGroupingEntryCountOverflow, L"临时大小组条目数溢出。") \
    X(CoreGroupingFinalizeFailed, L"无法完成临时大小组元数据。") \
    X(CoreGroupingFlushFailed, L"无法刷新临时大小组元数据。") \
    X(CoreGroupingCallbackRequired, L"必须提供大小组文件回调。") \
    X(CoreGroupingReopenFailed, L"无法重新打开临时大小组元数据。") \
    X(CoreGroupingInvalidHeader, L"临时大小组元数据包含无效头。") \
    X(CoreGroupingMismatchedSize, L"临时大小组元数据包含不匹配的文件大小。") \
    X(CoreGroupingOptionsRequired, L"必须提供组回调和正数的内存组上限。") \
    X(CoreGroupingCandidateCountOverflow, L"候选数量溢出。") \
    X(CoreGroupingInputOrderViolation, L"Everything 候选没有按要求的大小顺序返回。") \
    X(CoreGroupingNoTempStorage, L"大小组超过内存上限，但没有可用的临时存储。") \
    X(CoreScanSampleFailed, L"采样候选文件失败。") \
    X(CoreScanFullHashFailed, L"计算完整哈希失败。") \
    X(CoreScanByteComparisonFailed, L"比较候选文件的完整内容失败。") \
    X(CoreScanConnecting, L"正在连接 Everything 并获取候选文件…") \
    X(CoreScanVerifying, L"正在验证重复内容…") \
    X(CoreScanStopping, L"正在停止扫描…") \
    X(CoreScanStopped, L"扫描已停止。") \
    X(CoreScanDiscovering, L"正在从 Everything 获取候选文件…") \
    X(CoreScanCompleted, L"扫描完成。") \
    X(CoreScanPaused, L"扫描已暂停。") \
    X(CoreScanFailedFallback, L"扫描失败，未提供进一步的错误信息。") \
    X(CoreCleanupOperationFailedTemplate, L"{0} 失败（Win32 错误 {1}）。") \
    X(CoreCleanupMissingTarget, L"清理请求不包含目标路径。") \
    X(CoreCleanupRetainedPathRequired, L"用户确认的候选清理必须保留另一条路径。") \
    X(CoreCleanupMissingIdentity, L"清理请求不包含已确认的文件身份。") \
    X(CoreCleanupMetadataMismatch, L"清理请求元数据与已确认的文件身份不匹配。") \
    X(CoreCleanupVerificationRequired, L"只有完整哈希或全字节确认的组才能移入回收站。") \
    X(CoreCleanupDifferentRetainedPath, L"清理请求必须保留另一条已确认路径。") \
    X(CoreCleanupRetainedIdentityMismatch, L"保留文件元数据与其已确认身份不匹配。") \
    X(CoreCleanupMissingDigest, L"哈希已确认的清理请求缺少预期摘要。") \
    X(CoreCleanupUnknownVerificationMode, L"未知验证方式。") \
    X(CoreCleanupDirectoryUnsupported, L"EveryTwins 不能将目录和重解析点移入回收站。") \
    X(CoreCleanupChangedAfterVerification, L"文件在重复确认后已更改或被替换。") \
    X(CoreCleanupAuditPathEmpty, L"回收站审计日志路径为空。") \
    X(CoreCleanupAuditDirectoryCreateFailed, L"无法创建回收站审计目录。") \
    X(CoreCleanupAuditOpenFailed, L"无法以追加方式打开回收站审计日志。") \
    X(CoreCleanupVolumeUnsupported, L"只支持具有明确 Shell 回收站语义的本地固定卷或可移动卷。") \
    X(CoreCleanupComInitializationFailed, L"无法初始化 Windows Shell 回收站操作所需的 COM。") \
    X(CoreCleanupFileOperationCreateFailed, L"无法创建 Windows Shell 文件操作对象。") \
    X(CoreCleanupRecycleFlagsRejected, L"Windows Shell 拒绝了仅回收站操作所需的标志。") \
    X(CoreCleanupShellResolveFailed, L"Windows Shell 无法解析要移入回收站的文件。") \
    X(CoreCleanupShellIncomplete, L"Windows Shell 未完成回收站操作。") \
    X(CoreCleanupShellAborted, L"Windows Shell 中止了回收站操作。") \
    X(CoreCleanupMovedToRecycleBin, L"已移至 Windows 回收站。") \
    X(CoreCleanupPreflightCancelled, L"清理前检查已取消。") \
    X(CoreCleanupUserCandidatePreflight, L"用户确认的元数据/采样候选检查完成；未验证内容相等。") \
    X(CoreCleanupFullHashRecheckFailed, L"重新计算完整哈希失败。") \
    X(CoreCleanupFullHashChanged, L"文件在重新检查哈希期间已更改或被替换。") \
    X(CoreCleanupFullHashMismatch, L"文件不再具有确认该重复组时的哈希摘要。") \
    X(CoreCleanupByteRecheckFailed, L"重新检查全字节匹配失败。") \
    X(CoreCleanupByteMismatch, L"所选文件不再与保留文件逐字节匹配。") \
    X(CoreCleanupPreflightCompleted, L"清理前检查完成；尚未请求 Shell 操作。") \
    X(CoreCleanupLocalAppDataFailed, L"定位 LocalAppData 审计目录时无法初始化 COM。") \
    X(CoreCleanupLocalAppDataMissing, L"无法定位当前用户的 LocalAppData 回收站审计日志目录。") \
    X(CoreCleanupAuditDirectoryPerUserFailed, L"无法创建当前用户的回收站审计目录。") \
    X(CoreCleanupAuditAppendFailed, L"无法追加回收站审计记录。") \
    X(CoreCleanupAuditWriteFailed, L"写入回收站审计记录失败。") \
    X(CoreCleanupAuditAppendResultFailed, L"回收站审计结果无法追加。") \
    X(CoreCleanupOpenUserCandidate, L"打开用户选择的候选文件进行清理前检查") \
    X(CoreCleanupReadUserCandidateIdentity, L"读取用户选择的候选文件身份进行清理前检查") \
    X(CoreCleanupOpenFile, L"打开文件进行清理前检查") \
    X(CoreCleanupReadFileIdentity, L"读取文件身份进行清理前检查") \
    X(CliUsage, L"EveryTwins BLAKE3 重复文件验证器\n\n用法：\n  everytwins_cli [选项]\n\n选项：\n  --min-size <bytes|KiB|MiB|GiB|TiB>  最小文件大小（默认：1 MiB）\n  --include <directory>                包含目录；可重复指定\n  --exclude <directory>                排除目录；可重复指定\n  --ascending                          先枚举较小的候选组\n  --limit <count>                      在输出指定数量的大小组后停止\n  --max-group-entries <count>          每组保留的元数据条目数（默认：4096）\n  --sample-only                        报告采样匹配，不执行完整验证\n  --metadata-only                      跳过采样读取，仅输出元数据\n  --help                               显示此帮助\n\n该原型要求本机运行 Everything 1.5，只使用固定 NTFS/ReFS 卷中的索引候选。默认两个阶段都使用 BLAKE3-256；小文件只读取一次并复用完整摘要，大文件先进行五点采样再完整验证。\n--sample-only 会将大文件匹配报告为采样匹配；程序不会删除文件，也不会递归扫描。\n") \
    X(CliUnknownOptionTemplate, L"未知选项：{0}") \
    X(CliMissingValueTemplate, L"缺少 {0} 的值") \
    X(CliInvalidMinSizeTemplate, L"--min-size 值无效：{0}") \
    X(CliIncludeEmpty, L"--include 不能为空。") \
    X(CliExcludeEmpty, L"--exclude 不能为空。") \
    X(CliInvalidLimitTemplate, L"--limit 值无效：{0}") \
    X(CliInvalidMaxGroupEntriesTemplate, L"--max-group-entries 值无效：{0}") \
    X(CliErrorPrefix, L"错误：") \
    X(CliSdkErrorTemplate, L"（Everything SDK 错误 {0}）") \
    X(CliStatusSuccess, L"成功") \
    X(CliStatusInvalidOptions, L"选项无效") \
    X(CliStatusUnavailable, L"不可用") \
    X(CliStatusAccessDenied, L"访问被拒绝") \
    X(CliStatusUnsupported, L"不支持的文件") \
    X(CliStatusChanged, L"扫描期间已变化") \
    X(CliStatusCancelled, L"已取消") \
    X(CliStatusIoError, L"I/O 错误") \
    X(CliStatusUnknown, L"未知") \
    X(CliUnitBytes, L"字节") \
    X(CliByteCountWithBytesTemplate, L"（{0} 字节）") \
    X(CliConnectedTemplate, L"已连接到 Everything {0}\n快速大小排序：{1}\n") \
    X(CliYes, L"是") \
    X(CliNo, L"否") \
    X(CliSizeGroupTemplate, L"\n[大小组 {0}] {1}，{2} 个文件{3}\n") \
    X(CliMetadataSpooled, L" [元数据已处理]") \
    X(CliSampleStatusTemplate, L" [采样 {0}]\n") \
    X(CliFullCoverageTemplate, L" [完整 BLAKE3 {0} 字节；覆盖范围=完整]\n") \
    X(CliSampledCoverageTemplate, L" [已采样 {0} 字节；覆盖范围=采样]\n") \
    X(CliSizeGroupOutputStopped, L"大小组输出意外停止。") \
    X(CliContentMatchedTemplate, L"  内容匹配（完整 BLAKE3 覆盖）：{0} × {1}\n") \
    X(CliSampleMatchedTemplate, L"  采样匹配（仅候选）：{0} × {1}\n") \
    X(CliSampleMatchedFollowupTemplate, L"  采样匹配（仅候选）：{0} × {1}；接下来执行完整验证\n") \
    X(CliFullHashReused, L" [复用完整哈希；未进行第二次读取]\n") \
    X(CliFullHashStatusTemplate, L" [完整哈希 {0}]\n") \
    X(CliFullHashedTemplate, L" [已计算完整哈希 {0} 字节]\n") \
    X(CliDuplicateConfirmedTemplate, L"  已确认重复（BLAKE3）：{0} × {1}\n") \
    X(CliFullHashSummaryTemplate, L"  完整哈希淘汰：{0} 个候选\n  完整哈希读取失败：{1} 个候选\n  已确认重复：{2} 个候选，分属 {3} 组\n") \
    X(CliSampleSummaryTemplate, L"  采样淘汰：{0} 个候选\n  采样读取失败：{1} 个候选\n  采样匹配：{2} 个候选，分属 {3} 组\n") \
    X(CliQuerySummaryTemplate, L"\n查询：{0}\nEverything 快照结果：{1}\n文件结果：{2}\n输出候选：{3}\n范围外跳过：{4}\nEverything 根结果跳过：{5}\n重解析点跳过：{6}\n不支持卷跳过：{7}\n无效结果跳过：{8}\n") \
    X(CliGroupingSummaryTemplate, L"\n收到的大小组：{0}\n输出的大小组：{1}\n丢弃的单例候选：{2}\n最大大小组：{3} 个文件\n最大内存组条目数：{4}\n元数据记录组：{5}\n记录元数据条目：{6}\n") \
    X(CliSampleOverallSummaryTemplate, L"\n读取的采样候选：{0}\n读取的采样字节：{1}\n完整覆盖的小文件：{2}\n采样读取失败：{3}\n采样淘汰候选：{4}\n采样匹配候选：{5}，分属 {6} 组\n") \
    X(CliSampleOnlyModeTemplate, L"模式：仅采样；大文件匹配是候选匹配，而完整覆盖的小文件匹配是内容匹配。\n") \
    X(CliFullHashOverallSummaryTemplate, L"\n完整哈希读取：{0}\n完整哈希成功：{1}\n无需第二次读取而复用的完整哈希结果：{2}\n读取的完整哈希字节：{3}\n完整哈希读取失败：{4}\n完整哈希淘汰候选：{5}\n已确认重复候选：{6}，分属 {7} 组\n已确认组使用完整哈希；严格逐字节比对尚未实现。\n") \
    X(CliLimitStopped, L"枚举因 --limit 停止。\n")

} // namespace

const wchar_t* SimplifiedChineseText(const TextId id) noexcept {
    switch (id) {
#define EVERYTWINS_RETURN_ZH_TEXT(name, value) \
    case TextId::name: \
        return value;
        EVERYTWINS_ZH_TEXTS(EVERYTWINS_RETURN_ZH_TEXT)
#undef EVERYTWINS_RETURN_ZH_TEXT
    default:
        return L"";
    }
}

} // namespace everytwins
