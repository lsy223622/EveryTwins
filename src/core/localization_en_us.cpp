#include "everytwins/localization.h"

namespace everytwins {
namespace {

// Keep the English catalog in the same TextId order as the Chinese catalog.
// The identifiers are the translation contract; edit the right-hand side
// without changing callers.
#define EVERYTWINS_EN_US_TEXTS(X) \
    X(AppTitle, L"EveryTwins") \
    X(Unknown, L"Unknown") \
    X(DriveSeparator, L", ") \
    X(GuiUnitBytes, L"B") \
    X(GuiUnitKib, L"KiB") \
    X(GuiUnitMib, L"MiB") \
    X(GuiUnitGib, L"GiB") \
    X(GuiUnitTib, L"TiB") \
    X(GuiColumnName, L"Name") \
    X(GuiColumnPath, L"Path") \
    X(GuiColumnFileSize, L"File size") \
    X(GuiColumnCopies, L"Copies") \
    X(GuiColumnLogicalDuplicate, L"Logical duplicate") \
    X(GuiColumnVerification, L"Verification") \
    X(GuiColumnResult, L"Result") \
    X(GuiColumnDetails, L"Details") \
    X(GuiRangeEditorTitle, L"Edit scan range") \
    X(GuiIncludeDirectory, L"Included directories") \
    X(GuiExcludeDirectory, L"Excluded directories") \
    X(GuiAdd, L"Add...") \
    X(GuiRemove, L"Remove") \
    X(GuiOk, L"OK") \
    X(GuiCancel, L"Cancel") \
    X(GuiIncludeFolderDialogTitle, L"Select a folder to include") \
    X(GuiExcludeFolderDialogTitle, L"Select a folder to exclude") \
    X(GuiDiagnosticsTitle, L"Scan statistics and errors") \
    X(GuiDiagnosticsSummaryLabel, L"Current scan statistics") \
    X(GuiDiagnosticsErrorLabelTemplate, L"Errors (keeping the latest {0})") \
    X(GuiClose, L"Close") \
    X(GuiNoSingleFileErrors, L"No single-file errors were recorded in this scan.") \
    X(GuiDiagnosticsCandidatesTemplate, L"Candidates: Everything {0}; verifiable {1}; skipped {2}") \
    X(GuiDiagnosticsSkippedTemplate, L"Skipped: out of scope {0}, root results {1}, reparse points {2}, unsupported volumes {3}, invalid results {4}") \
    X(GuiDiagnosticsGroupsTemplate, L"Candidate groups: started {0}, checked {1}") \
    X(GuiDiagnosticsSampleTemplate, L"Sample hash: {0} files, read {1}, failed {2}, rejected {3}") \
    X(GuiDiagnosticsFullHashTemplate, L"Full hash: computed {0}, reused {1}, read {2}, failed {3}") \
    X(GuiDiagnosticsByteComparisonTemplate, L"Byte comparison: {0} attempts, read {1}, failed {2}, mismatched {3}") \
    X(GuiDiagnosticsConfirmedTemplate, L"Confirmed: {0} groups / {1} files; duplicate data {2}") \
    X(GuiSessionErrorTemplate, L"Session: {0}") \
    X(GuiPathErrorTemplate, L"{0} — {1}") \
    X(GuiCleanupStatusMoved, L"Moved to Recycle Bin") \
    X(GuiCleanupStatusReady, L"Ready for Recycle Bin") \
    X(GuiCleanupStatusInvalidRequest, L"Invalid cleanup request") \
    X(GuiCleanupStatusUnconfirmed, L"Content not confirmed") \
    X(GuiCleanupStatusUnavailable, L"File unavailable") \
    X(GuiCleanupStatusAccessDenied, L"Access denied") \
    X(GuiCleanupStatusUnsupported, L"Unsupported file or volume") \
    X(GuiCleanupStatusChanged, L"Changed since verification") \
    X(GuiCleanupStatusMismatch, L"Revalidation mismatch") \
    X(GuiCleanupStatusCancelled, L"Cancelled") \
    X(GuiCleanupStatusRecycleUnavailable, L"Recycle Bin unavailable") \
    X(GuiCleanupStatusShellFailed, L"Shell Recycle Bin operation failed") \
    X(GuiCleanupStatusAuditFailed, L"Audit write failed") \
    X(GuiCleanupStatusIoFailed, L"File I/O failed") \
    X(GuiCleanupStatusIncomplete, L"Incomplete Recycle Bin state") \
    X(GuiCleanupStatusUnknown, L"Unknown result") \
    X(GuiCleanupHistoryTitle, L"Cleanup history") \
    X(GuiHistoryAuditWritten, L"Audit record written.") \
    X(GuiHistoryNoFurtherError, L"No further error information.") \
    X(GuiHistoryPhysicalEstimate, L" Physical estimate:") \
    X(GuiHistoryIdentityIncomplete, L"Identity not fully confirmed.") \
    X(GuiHistoryAfterSuccessTemplate, L"{0} -> {1} (after success).") \
    X(GuiHistoryNotDeducted, L" This item was not successfully moved to the Recycle Bin; the estimate was not deducted.") \
    X(GuiScopeLabel, L"Scan range") \
    X(GuiScopeAllIndexed, L"All indexed files") \
    X(GuiScopeSingleFolder, L"One folder") \
    X(GuiScopeCustom, L"Custom include/exclude range") \
    X(GuiBrowse, L"Browse...") \
    X(GuiEditRange, L"Edit range...") \
    X(GuiMinimumSizeLabel, L"Minimum size") \
    X(GuiMinimumSize1MiB, L"1 MiB") \
    X(GuiMinimumSize10MiB, L"10 MiB") \
    X(GuiMinimumSize100MiB, L"100 MiB") \
    X(GuiMinimumSize1GiB, L"1 GiB") \
    X(GuiUnlimited, L"Unlimited") \
    X(GuiScanOrderLabel, L"Scan order") \
    X(GuiOrderDescending, L"File size: largest first") \
    X(GuiOrderAscending, L"File size: smallest first") \
    X(GuiVerificationLabel, L"Verification") \
    X(GuiVerificationMetadataOption, L"Metadata only (not recommended, low confidence)") \
    X(GuiVerificationSampleOption, L"Sample hash (fast, manual review recommended)") \
    X(GuiVerificationFullOption, L"Full hash (slower, high confidence)") \
    X(GuiVerificationByteOption, L"Byte-for-byte (not recommended, slow)") \
    X(GuiMatchFileName, L"Same filename only") \
    X(GuiPreviewNameNone, L"Name: no file selected") \
    X(GuiPreviewNameLoading, L"Name: loading...") \
    X(GuiPreviewNamePrefix, L"Name: ") \
    X(GuiPreviewTypePrefix, L"Type: ") \
    X(GuiPreviewSizePrefix, L"Size: ") \
    X(GuiPreviewLocationPrefix, L"Location: ") \
    X(GuiPreviewCreatedPrefix, L"Created: ") \
    X(GuiPreviewModifiedPrefix, L"Modified: ") \
    X(GuiPreviewFileType, L"File") \
    X(GuiReady, L"Ready") \
    X(GuiMenuStart, L"Start scan") \
    X(GuiMenuPause, L"Pause") \
    X(GuiMenuStop, L"Stop") \
    X(GuiMenuDiagnostics, L"Scan statistics...") \
    X(GuiMenuCleanupChecked, L"Clean checked files") \
    X(GuiMenuCleanupHistory, L"Cleanup history...") \
    X(GuiMenuAbout, L"About EveryTwins") \
    X(GuiMenuHelp, L"Help") \
    X(GuiAboutText, L"EveryTwins uses Everything 1.5 for candidate metadata and verifies only candidates.\n\nVerification modes include metadata, sample hash, full hash, and byte-for-byte comparison.") \
    X(GuiOpenDefaultFailedTemplate, L"Unable to open the file with the system default handler: {0}") \
    X(GuiLocatePathFailedTemplate, L"Unable to locate the file path: {0}") \
    X(GuiOpenFolderFailedTemplate, L"Unable to open the file's containing folder: {0}") \
    X(GuiOpenContextMenuInitFailedTemplate, L"Unable to initialize the system context menu: {0}") \
    X(GuiOpenContextMenuObjectFailedTemplate, L"Unable to locate the system context-menu object: {0}") \
    X(GuiLocateParentFailedTemplate, L"Unable to locate the file's parent directory: {0}") \
    X(GuiContextMenuUnavailableTemplate, L"The system did not provide a context menu for this file: {0}") \
    X(GuiContextMenuCreateFailedTemplate, L"Unable to create the system context menu: {0}") \
    X(GuiContextMenuOpenPath, L"Open path") \
    X(GuiResultFile, L"File") \
    X(GuiResultGroupFiles, L"Group files") \
    X(GuiResultCandidateMetadata, L"Same-size candidate (not read)") \
    X(GuiResultCandidateSample, L"Sample-hash candidate (not confirmed)") \
    X(GuiResultConfirmedFull, L"Confirmed by full hash") \
    X(GuiResultConfirmedByte, L"Confirmed byte-for-byte") \
    X(GuiSelectionConstraint, L"Each group must keep at least one unchecked file; uncheck another file first.") \
    X(GuiCleanupAlreadyRunningStatus, L"Recycle Bin cleanup is running; please wait for it to finish.") \
    X(GuiBatchNoSelection, L"Check at least one file to move to the Recycle Bin. Each group must keep one unchecked file.") \
    X(GuiBatchConfirmationTemplate, L"{0} checked files will be moved to the Recycle Bin.\n\nThe selected verification mode will be rechecked before cleanup.\n\nOne unchecked file will be retained in each group. Continue?") \
    X(GuiBatchConfirmationTitle, L"Confirm batch move to Recycle Bin") \
    X(GuiCleanupResultsCreateFailed, L"Unable to create the cleanup history window.") \
    X(GuiCleanupAlreadyRunning, L"A Recycle Bin cleanup is already running.") \
    X(GuiCleanupPlanIncomplete, L"The selected cleanup plan is incomplete; no operation was performed.") \
    X(GuiCleanupPlanFailed, L"Some items failed the safe cleanup plan check; no operation was performed.") \
    X(GuiCleanupAuditPrepareFailed, L"Unable to prepare the Recycle Bin audit log; no files were moved.") \
    X(GuiCleanupStartingTemplate, L"Running cleanup preflight and moving to the Recycle Bin: 0 / {0}") \
    X(GuiCleanupRunningTemplate, L"Cleaning up: 0 / {0} items processed (the list keeps the latest 512; the complete audit is in local JSONL).") \
    X(GuiCleanupFinishedAuditTemplate, L"Recycle Bin cleanup complete: processed {0} / {1} items. See the local audit log for each result.") \
    X(GuiCleanupFinishedTemplate, L"Cleanup complete: processed {0} / {1} items (the list keeps the latest 512; the complete audit is in local JSONL).") \
    X(GuiCleanupItemMovedTemplate, L"Moved to the Recycle Bin ({0} / {1}): {2}") \
    X(GuiCleanupItemIncomplete, L"Recycle Bin move incomplete.") \
    X(GuiCleanupItemFailedTemplate, L"Not moved ({0} / {1}): {2} — {3}") \
    X(GuiCleanupRunningUpdateTemplate, L"Cleaning up: {0} / {1} items processed (the list keeps the latest 512; the complete audit is in local JSONL).") \
    X(GuiScopeCustomSummaryTemplate, L"Include {0} directories; exclude {1} directories") \
    X(GuiRangeEditorCreateFailed, L"Unable to create the range editor window.") \
    X(GuiDiagnosticsCreateFailed, L"Unable to create the scan statistics window.") \
    X(GuiDiagnosticFallback, L"No further information is available.") \
    X(GuiBrowseTitle, L"Select a folder to include") \
    X(GuiMinimumSizeInvalid, L"The minimum-size format is invalid. Use for example 10 MiB, 1 GiB, or \"Unlimited\".") \
    X(GuiChooseIncludeFolder, L"Please choose a folder to include.") \
    X(GuiCustomScopeEmpty, L"Add at least one included or excluded directory in \"Edit range...\" first.") \
    X(GuiSessionStartFailed, L"Unable to start the scan session.") \
    X(GuiConnecting, L"Connecting to Everything and retrieving candidates...") \
    X(GuiResuming, L"Resuming scan...") \
    X(GuiPausePending, L"Pause will take effect at the current safe read boundary...") \
    X(GuiStopping, L"Stopping scan...") \
    X(GuiScanning, L"Scanning...") \
    X(GuiPaused, L"Paused") \
    X(GuiScanCompleted, L"Scan complete") \
    X(GuiScanStopped, L"Scan stopped") \
    X(GuiScanFailed, L"Scan failed") \
    X(GuiMenuResume, L"Resume") \
    X(GuiCompactScanning, L"Scanning...") \
    X(GuiStatusValidatingPrefix, L"Verifying: ") \
    X(GuiStatusConnectingPrefix, L"Connecting") \
    X(GuiStatusResumingPrefix, L"Resuming") \
    X(GuiStatusPausingPrefix, L"Pausing at the current") \
    X(GuiStatusSelected, L"Selected") \
    X(GuiStatusGroupsTemplate, L"Groups {0}/{1}") \
    X(GuiStatusFilesTemplate, L"Files {0}/{1}") \
    X(GuiStatusVolumeTemplate, L"Size {0}/{1}") \
    X(GuiStatusCompactTemplate, L"{0}  |  {1}  {2}  {3}  {4}") \
    X(GuiCleanupHistoryInitial, L"No Recycle Bin cleanup has been run in this session.") \
    X(GuiMainWindowCreateFailed, L"Unable to create the EveryTwins main window.") \
    X(CoreWin32AccessDeniedTemplate, L"Access denied while {0}. Win32 error {1}.") \
    X(CoreWin32UnavailableTemplate, L"File unavailable while {0}. Win32 error {1}.") \
    X(CoreWin32IoTemplate, L"I/O failed while {0}. Win32 error {1}.") \
    X(CoreCandidateDirectoryTemplate, L"The candidate is a directory or reparse point while {0}.") \
    X(CoreByteChangedIndexed, L"The candidate changed or was replaced since Everything indexed it.") \
    X(CoreByteChangedAfterFullHash, L"The candidate changed or was replaced since full-hash verification.") \
    X(CoreByteInvalidOptions, L"Byte-comparison options or candidate paths are invalid.") \
    X(CoreByteCancelled, L"Byte comparison was cancelled.") \
    X(CoreByteAllocateBuffers, L"Unable to allocate byte-comparison buffers.") \
    X(CoreByteCancelledByProgress, L"The progress callback cancelled byte comparison.") \
    X(CoreByteEndedOrChanged, L"The candidate ended early or changed during byte comparison.") \
    X(CoreByteChangedDuring, L"The candidate changed during byte comparison.") \
    X(CoreByteOpenFirst, L"Open the first candidate file") \
    X(CoreByteOpenSecond, L"Open the second candidate file") \
    X(CoreByteReadFirstIdentity, L"Read the identity of the first candidate file") \
    X(CoreByteReadSecondIdentity, L"Read the identity of the second candidate file") \
    X(CoreByteReadFirst, L"Read the first candidate file") \
    X(CoreByteReadSecond, L"Read the second candidate file") \
    X(CoreByteRecheckFirstIdentity, L"Recheck the identity of the first candidate file") \
    X(CoreByteRecheckSecondIdentity, L"Recheck the identity of the second candidate file") \
    X(CoreFullInvalidOptions, L"Full-hash options or the candidate path are invalid.") \
    X(CoreFullCancelled, L"Full hashing was cancelled.") \
    X(CoreFullChangedBeforeHash, L"The candidate size changed before full hashing started.") \
    X(CoreFullModifiedBeforeHash, L"The candidate modification time changed before full hashing started.") \
    X(CoreFullAllocateBuffer, L"Unable to allocate the full-hash buffer.") \
    X(CoreFullCancelledByProgress, L"The progress callback cancelled full hashing.") \
    X(CoreFullEnded, L"The candidate ended before full hashing completed.") \
    X(CoreFullChangedDuring, L"The candidate changed during full hashing.") \
    X(CoreFullOpenCandidate, L"Open the candidate file for full hashing") \
    X(CoreFullReadIdentity, L"Read the candidate file identity for full hashing") \
    X(CoreFullReadCandidate, L"Read the candidate file for full hashing") \
    X(CoreFullRecheckIdentity, L"Recheck the candidate file identity after full hashing") \
    X(CoreSampleCancelled, L"Sample hashing was cancelled.") \
    X(CoreSampleOffsetTooLarge, L"The sample offset is too large for Windows file I/O.") \
    X(CoreSampleEnded, L"The candidate ended before sample reading started.") \
    X(CoreSampleInvalidOptions, L"Sample-hash options or the candidate path are invalid.") \
    X(CoreSampleThresholdInvalid, L"The full-read threshold must fit five sample windows.") \
    X(CoreSampleAllocateBuffer, L"Unable to allocate the sample buffer.") \
    X(CoreSampleOpenCandidate, L"Open the candidate file for sampling") \
    X(CoreSampleReadIdentity, L"Read the candidate file identity for sampling") \
    X(CoreSampleSeekRegion, L"Seek to the sample region") \
    X(CoreSampleReadRegion, L"Read the sample region") \
    X(CoreSampleRecheckIdentity, L"Recheck the candidate file identity after sampling") \
    X(CoreSampleChangedDuring, L"The candidate changed during sampling.") \
    X(CoreSdkNoError, L"The SDK reported no error.") \
    X(CoreSdkOutOfMemory, L"Everything 1.5 SDK could not allocate memory.") \
    X(CoreSdkNotFound, L"Everything 1.5 IPC named-pipe server was not found.") \
    X(CoreSdkDisconnected, L"Everything 1.5 IPC connection was disconnected.") \
    X(CoreSdkInvalidParameter, L"Everything 1.5 SDK received an invalid parameter.") \
    X(CoreSdkRejected, L"The Everything 1.5 server rejected the request.") \
    X(CoreSdkCancelled, L"The Everything 1.5 request was cancelled.") \
    X(CoreSdkInternalError, L"The Everything 1.5 server reported an internal error.") \
    X(CoreSdkInvalidResponse, L"The Everything 1.5 server returned an invalid response.") \
    X(CoreSdkErrorTemplate, L"Everything 1.5 SDK returned error {0}.") \
    X(CoreEverythingSearchText, L"Search text") \
    X(CoreEverythingSizeSort, L"Size sort") \
    X(CoreEverythingPathProperty, L"Path property") \
    X(CoreEverythingNameProperty, L"Name property") \
    X(CoreEverythingSizeProperty, L"Size property") \
    X(CoreEverythingModifiedProperty, L"Modified-time property") \
    X(CoreEverythingAttributesProperty, L"Attributes field") \
    X(CoreEverythingNoResultList, L"No result list") \
    X(CoreEverythingNoSort, L"No sort setting") \
    X(CoreEverythingPropertySortTemplate, L"Property {0} {1}") \
    X(CoreEverythingAscending, L"ascending") \
    X(CoreEverythingDescending, L"descending") \
    X(CoreEverythingAccessDeniedTemplate, L"Access to the Everything 1.5 named-pipe instance \"{0}\" was denied. {1}") \
    X(CoreEverythingDefaultInstance, L"default instance") \
    X(CoreEverythingAttemptedDefaultInstances, L"The default and 1.5a instances were attempted.") \
    X(CoreEverythingAttemptedConfiguredInstances, L"The configured Everything instance names were attempted.") \
    X(CoreEverythingSameUserHint, L"Make sure Everything and EveryTwins run under the same Windows user account and privilege level.") \
    X(CoreEverythingVersionRequiredTemplate, L"Everything 1.5 or newer is required; detected {0}.") \
    X(CoreEverythingCallbackRequired, L"A candidate callback is required.") \
    X(CoreEverythingDisconnected, L"The Everything 1.5 IPC client is disconnected.") \
    X(CoreEverythingConfigureFailedTemplate, L"Failed to configure the Everything search request at step {0}: {1}") \
    X(CoreEverythingExecuteFailedTemplate, L"Failed to execute the Everything search request: {0}") \
    X(CoreEverythingUnexpectedSortTemplate, L"Everything returned an unexpected result order; expected Size {0}, actual {1}.") \
    X(CoreEverythingSnapshotChanged, L"Everything changed the candidate result list while pages were being read; scan again to obtain a new snapshot.") \
    X(CoreEverythingEmptyViewport, L"Everything returned an empty candidate viewport before the snapshot completed.") \
    X(CoreGroupingEmptyPath, L"An empty or excessively long candidate path cannot be processed.") \
    X(CoreGroupingWriteMetadataFailed, L"Unable to write candidate metadata to temporary storage.") \
    X(CoreGroupingWritePathFailed, L"Unable to write the candidate path to temporary storage.") \
    X(CoreGroupingUnexpectedEnd, L"Temporary group metadata ended unexpectedly.") \
    X(CoreGroupingInvalidRecord, L"Temporary group metadata contains an invalid record.") \
    X(CoreGroupingTruncatedPath, L"Temporary group metadata contains a truncated path.") \
    X(CoreGroupingTempDirectoryUnavailable, L"The Windows temporary directory is unavailable.") \
    X(CoreGroupingCreateTempDirectoryFailed, L"Unable to create the EveryTwins temporary storage directory.") \
    X(CoreGroupingCreateSessionDirectoryFailed, L"Unable to create the session temporary storage directory.") \
    X(CoreGroupingUniqueDirectoryFailed, L"Unable to allocate a unique session temporary storage directory.") \
    X(CoreGroupingOpenFileFailed, L"Unable to open the temporary size-group file.") \
    X(CoreGroupingInitializeFileFailed, L"Unable to initialize the temporary size-group file.") \
    X(CoreGroupingNotWritable, L"The temporary size-group file is not writable.") \
    X(CoreGroupingEntryCountOverflow, L"The temporary size-group entry count overflowed.") \
    X(CoreGroupingFinalizeFailed, L"Unable to finalize temporary size-group metadata.") \
    X(CoreGroupingFlushFailed, L"Unable to flush temporary size-group metadata.") \
    X(CoreGroupingCallbackRequired, L"A size-group file callback is required.") \
    X(CoreGroupingReopenFailed, L"Unable to reopen temporary size-group metadata.") \
    X(CoreGroupingInvalidHeader, L"Temporary size-group metadata contains an invalid header.") \
    X(CoreGroupingMismatchedSize, L"Temporary size-group metadata contains a mismatched file size.") \
    X(CoreGroupingOptionsRequired, L"A group callback and a positive in-memory group limit are required.") \
    X(CoreGroupingCandidateCountOverflow, L"The candidate count overflowed.") \
    X(CoreGroupingInputOrderViolation, L"Everything candidates were not returned in the requested size order.") \
    X(CoreGroupingNoTempStorage, L"The size group exceeded the memory limit, but temporary storage is unavailable.") \
    X(CoreScanSampleFailed, L"Failed to sample a candidate file.") \
    X(CoreScanFullHashFailed, L"Failed to compute a full hash.") \
    X(CoreScanByteComparisonFailed, L"Failed to compare the complete contents of candidate files.") \
    X(CoreScanConnecting, L"Connecting to Everything and retrieving candidate files...") \
    X(CoreScanVerifying, L"Verifying duplicate contents...") \
    X(CoreScanStopping, L"Stopping scan...") \
    X(CoreScanStopped, L"Scan stopped.") \
    X(CoreScanDiscovering, L"Retrieving candidates from Everything...") \
    X(CoreScanCompleted, L"Scan complete.") \
    X(CoreScanPaused, L"Scan paused.") \
    X(CoreScanFailedFallback, L"Scan failed; no further information is available.") \
    X(CoreCleanupOperationFailedTemplate, L"{0} failed (Win32 error {1}).") \
    X(CoreCleanupMissingTarget, L"The cleanup request does not contain a target path.") \
    X(CoreCleanupRetainedPathRequired, L"User-confirmed candidate cleanup must retain another path.") \
    X(CoreCleanupMissingIdentity, L"The cleanup request does not contain a confirmed file identity.") \
    X(CoreCleanupMetadataMismatch, L"Cleanup request metadata does not match the confirmed file identity.") \
    X(CoreCleanupVerificationRequired, L"Only groups confirmed by full hash or byte comparison can be moved to the Recycle Bin.") \
    X(CoreCleanupDifferentRetainedPath, L"The cleanup request must retain another confirmed path.") \
    X(CoreCleanupRetainedIdentityMismatch, L"Retained-file metadata does not match its confirmed identity.") \
    X(CoreCleanupMissingDigest, L"The hash-confirmed cleanup request has no expected digest.") \
    X(CoreCleanupUnknownVerificationMode, L"Unknown verification mode.") \
    X(CoreCleanupDirectoryUnsupported, L"EveryTwins cannot move directories or reparse points to the Recycle Bin.") \
    X(CoreCleanupChangedAfterVerification, L"The file changed or was replaced after duplicate confirmation.") \
    X(CoreCleanupAuditPathEmpty, L"The Recycle Bin audit-log path is empty.") \
    X(CoreCleanupAuditDirectoryCreateFailed, L"Unable to create the Recycle Bin audit directory.") \
    X(CoreCleanupAuditOpenFailed, L"Unable to open the Recycle Bin audit log for appending.") \
    X(CoreCleanupVolumeUnsupported, L"Only local fixed or removable volumes with clear Shell Recycle Bin semantics are supported.") \
    X(CoreCleanupComInitializationFailed, L"Unable to initialize COM for the Windows Shell Recycle Bin operation.") \
    X(CoreCleanupFileOperationCreateFailed, L"Unable to create the Windows Shell file-operation object.") \
    X(CoreCleanupRecycleFlagsRejected, L"Windows Shell rejected the flags required for a Recycle Bin-only operation.") \
    X(CoreCleanupShellResolveFailed, L"Windows Shell could not resolve the file to move to the Recycle Bin.") \
    X(CoreCleanupShellIncomplete, L"Windows Shell did not complete the Recycle Bin operation.") \
    X(CoreCleanupShellAborted, L"Windows Shell aborted the Recycle Bin operation.") \
    X(CoreCleanupMovedToRecycleBin, L"Moved to the Windows Recycle Bin.") \
    X(CoreCleanupPreflightCancelled, L"Cleanup preflight was cancelled.") \
    X(CoreCleanupUserCandidatePreflight, L"User-confirmed metadata/sample candidate check completed; content equality was not verified.") \
    X(CoreCleanupFullHashRecheckFailed, L"Unable to recompute the full hash.") \
    X(CoreCleanupFullHashChanged, L"The file changed or was replaced while its hash was being rechecked.") \
    X(CoreCleanupFullHashMismatch, L"The file no longer has the digest recorded when this duplicate group was confirmed.") \
    X(CoreCleanupByteRecheckFailed, L"Unable to recheck the byte-for-byte match.") \
    X(CoreCleanupByteMismatch, L"The selected file no longer matches the retained file byte for byte.") \
    X(CoreCleanupPreflightCompleted, L"Cleanup preflight completed; no Shell operation has been requested yet.") \
    X(CoreCleanupLocalAppDataFailed, L"COM initialization failed while locating the LocalAppData audit directory.") \
    X(CoreCleanupLocalAppDataMissing, L"Unable to locate the current user's LocalAppData Recycle Bin audit directory.") \
    X(CoreCleanupAuditDirectoryPerUserFailed, L"Unable to create the current user's Recycle Bin audit directory.") \
    X(CoreCleanupAuditAppendFailed, L"Unable to append the Recycle Bin audit record.") \
    X(CoreCleanupAuditWriteFailed, L"Writing the Recycle Bin audit record failed.") \
    X(CoreCleanupAuditAppendResultFailed, L"The Recycle Bin audit result could not be appended.") \
    X(CoreCleanupOpenUserCandidate, L"Open the user-selected candidate file for cleanup preflight") \
    X(CoreCleanupReadUserCandidateIdentity, L"Read the user-selected candidate file identity for cleanup preflight") \
    X(CoreCleanupOpenFile, L"Open the file for cleanup preflight") \
    X(CoreCleanupReadFileIdentity, L"Read the file identity for cleanup preflight") \
    X(CliUsage, L"EveryTwins BLAKE3 duplicate-file verifier\n\nUsage:\n  everytwins_cli [options]\n\nOptions:\n  --min-size <bytes|KiB|MiB|GiB|TiB>  Minimum file size (default: 1 MiB)\n  --include <directory>                Include directory; repeatable\n  --exclude <directory>                Exclude directory; repeatable\n  --ascending                          Enumerate smaller candidate groups first\n  --limit <count>                      Stop after outputting the requested number of size groups\n  --max-group-entries <count>          Metadata entries retained per group (default: 4096)\n  --sample-only                        Report sample matches without full verification\n  --metadata-only                      Skip sample reads and output metadata only\n  --help                               Show this help\n\nThis prototype requires a local Everything 1.5 instance and only uses indexed candidates on fixed NTFS/ReFS volumes. Both stages use BLAKE3-256 by default; small files are read once and their full digest is reused, while large files are sampled at five positions before full verification.\n--sample-only reports large-file matches as sample matches; the program does not delete files or recursively scan directories.\n") \
    X(CliUnknownOptionTemplate, L"Unknown option: {0}") \
    X(CliMissingValueTemplate, L"Missing a value for {0}") \
    X(CliInvalidMinSizeTemplate, L"Invalid --min-size value: {0}") \
    X(CliIncludeEmpty, L"--include cannot be empty.") \
    X(CliExcludeEmpty, L"--exclude cannot be empty.") \
    X(CliInvalidLimitTemplate, L"Invalid --limit value: {0}") \
    X(CliInvalidMaxGroupEntriesTemplate, L"Invalid --max-group-entries value: {0}") \
    X(CliErrorPrefix, L"Error: ") \
    X(CliSdkErrorTemplate, L" (Everything SDK error {0})") \
    X(CliStatusSuccess, L"Success") \
    X(CliStatusInvalidOptions, L"Invalid options") \
    X(CliStatusUnavailable, L"Unavailable") \
    X(CliStatusAccessDenied, L"Access denied") \
    X(CliStatusUnsupported, L"Unsupported file") \
    X(CliStatusChanged, L"Changed during scan") \
    X(CliStatusCancelled, L"Cancelled") \
    X(CliStatusIoError, L"I/O error") \
    X(CliStatusUnknown, L"Unknown") \
    X(CliUnitBytes, L"bytes") \
    X(CliByteCountWithBytesTemplate, L" ({0} bytes)") \
    X(CliConnectedTemplate, L"Connected to Everything {0}\nFast size sort: {1}\n") \
    X(CliYes, L"yes") \
    X(CliNo, L"no") \
    X(CliSizeGroupTemplate, L"\n[Size group {0}] {1}, {2} files{3}\n") \
    X(CliMetadataSpooled, L" [metadata spooled]") \
    X(CliSampleStatusTemplate, L" [sample {0}]\n") \
    X(CliFullCoverageTemplate, L" [full BLAKE3 {0} bytes; coverage=full]\n") \
    X(CliSampledCoverageTemplate, L" [sampled {0} bytes; coverage=sampled]\n") \
    X(CliSizeGroupOutputStopped, L"Size-group output stopped unexpectedly.") \
    X(CliContentMatchedTemplate, L"  Content match (full BLAKE3 coverage): {0} x {1}\n") \
    X(CliSampleMatchedTemplate, L"  Sample match (candidate only): {0} x {1}\n") \
    X(CliSampleMatchedFollowupTemplate, L"  Sample match (candidate only): {0} x {1}; full verification follows\n") \
    X(CliFullHashReused, L" [full hash reused; no second read]\n") \
    X(CliFullHashStatusTemplate, L" [full hash {0}]\n") \
    X(CliFullHashedTemplate, L" [full hash computed over {0} bytes]\n") \
    X(CliDuplicateConfirmedTemplate, L"  Duplicate confirmed (BLAKE3): {0} x {1}\n") \
    X(CliFullHashSummaryTemplate, L"  Full-hash rejects: {0} candidates\n  Full-hash read failures: {1} candidates\n  Duplicates confirmed: {2} candidates in {3} groups\n") \
    X(CliSampleSummaryTemplate, L"  Sample rejects: {0} candidates\n  Sample read failures: {1} candidates\n  Sample matches: {2} candidates in {3} groups\n") \
    X(CliQuerySummaryTemplate, L"\nQuery: {0}\nEverything snapshot results: {1}\nFile results: {2}\nCandidates output: {3}\nSkipped outside scope: {4}\nSkipped Everything root results: {5}\nSkipped reparse points: {6}\nSkipped unsupported volumes: {7}\nSkipped invalid results: {8}\n") \
    X(CliGroupingSummaryTemplate, L"\nSize groups received: {0}\nSize groups output: {1}\nSingleton candidates discarded: {2}\nLargest size group: {3} files\nMaximum in-memory group entries: {4}\nMetadata-spooled groups: {5}\nMetadata entries spooled: {6}\n") \
    X(CliSampleOverallSummaryTemplate, L"\nSample candidates read: {0}\nSample bytes read: {1}\nSmall files with full coverage: {2}\nSample read failures: {3}\nSample candidates rejected: {4}\nSample-matched candidates: {5} in {6} groups\n") \
    X(CliSampleOnlyModeTemplate, L"Mode: sample only; large-file matches are candidate matches, while small-file full-coverage matches are content matches.\n") \
    X(CliFullHashOverallSummaryTemplate, L"\nFull-hash reads: {0}\nFull-hash successes: {1}\nFull-hash results reused without a second read: {2}\nFull-hash bytes read: {3}\nFull-hash read failures: {4}\nFull-hash candidates rejected: {5}\nDuplicates confirmed: {6} candidates in {7} groups\nConfirmed groups use full hashes; strict byte-for-byte comparison is not implemented in the CLI.\n") \
    X(CliLimitStopped, L"Enumeration stopped because of --limit.\n")

} // namespace

const wchar_t* EnglishText(const TextId id) noexcept {
    switch (id) {
#define EVERYTWINS_RETURN_EN_US_TEXT(name, value) \
    case TextId::name: \
        return value;
        EVERYTWINS_EN_US_TEXTS(EVERYTWINS_RETURN_EN_US_TEXT)
#undef EVERYTWINS_RETURN_EN_US_TEXT
    default:
        return L"";
    }
}

} // namespace everytwins
