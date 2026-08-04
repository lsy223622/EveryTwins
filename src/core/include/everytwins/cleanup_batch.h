#pragma once

#include "everytwins/recycle_bin_cleanup.h"
#include "everytwins/scan_session.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <stop_token>
#include <string>
#include <vector>

namespace everytwins {

// The GUI keeps one selection bit per file in a duplicate group. These
// helpers keep the selection rule independent of Win32 controls so the same
// rule can be exercised by disposable fixture tests.
struct CleanupSelectionPlan final {
    std::shared_ptr<const DuplicateGroup> group{};
    std::size_t retained_index{};
    std::vector<std::size_t> target_indices{};
};

// Selects every deletable path when requested and always leaves the
// lexicographically first path unselected. Returns false for a mismatched
// selection vector and leaves it unchanged in that case.
[[nodiscard]] bool ApplyCleanupGroupSelection(
    const DuplicateGroup& group,
    bool select,
    std::vector<bool>& checked);

// Changes one file selection while preserving the rule that at least one
// path in the group remains unchecked. Returns false when the requested
// selection would violate that rule or the inputs are inconsistent.
[[nodiscard]] bool TrySetCleanupFileSelection(
    const DuplicateGroup& group,
    std::vector<bool>& checked,
    std::size_t file_index,
    bool selected);

// Converts the GUI's parallel result/selection vectors into one cleanup plan
// per selected group. The first unchecked path is the path retained for that
// plan; target order remains the original result order.
[[nodiscard]] std::vector<CleanupSelectionPlan> BuildCleanupSelectionPlans(
    const std::vector<std::shared_ptr<const DuplicateGroup>>& groups,
    const std::vector<std::vector<bool>>& checked);

// Applies the result-list mutation that follows a successful recycle. A
// failed or cancelled cleanup must not call this function, so its path stays
// visible. Returns true only when the requested group/path was removed.
[[nodiscard]] bool RemoveRecycledPathFromResults(
    std::vector<std::shared_ptr<const DuplicateGroup>>& groups,
    std::vector<bool>& expanded,
    std::vector<std::vector<bool>>& checked,
    std::uint64_t group_id,
    const std::filesystem::path& path);

struct CleanupBatchWorkItem final {
    std::uint64_t group_id{};
    std::filesystem::path path{};
    std::uint64_t logical_size{};
    std::chrono::system_clock::time_point verified_at{};
    std::shared_ptr<const DuplicateGroup> group{};
    std::size_t target_index{};
    RecycleBinCleanupItem item{};
};

struct CleanupBatchEvent final {
    std::uint64_t group_id{};
    std::filesystem::path path{};
    std::uint64_t logical_size{};
    RecycleBinCleanupResult result{};
    bool completed{};
    std::size_t completed_count{};
    std::size_t total_count{};
    bool physical_estimate_complete{};
    std::uint64_t selected_estimated_reclaim_before_bytes{};
    std::uint64_t selected_estimated_reclaim_after_bytes{};
};

// The production GUI injects an executor that calls ExecuteRecycleBinCleanup.
// Fixture tests inject a deterministic executor instead, so this batch loop
// can be tested without invoking the Windows Shell or touching user files.
using CleanupBatchExecutor = std::function<RecycleBinCleanupResult(
    const CleanupBatchWorkItem& work,
    const RecycleBinAuditContext& audit_context,
    std::stop_token stop_token)>;
using CleanupBatchEventSink = std::function<void(CleanupBatchEvent)>;

// Runs one group's cleanup items in order. It emits one event per attempted
// item and then one completed event, even when cancellation stops the loop.
// A target is removed from the pending physical-space estimate only after the
// executor reports Recycled.
void RunCleanupBatch(
    std::vector<CleanupBatchWorkItem> work_items,
    std::wstring session_id,
    std::uint64_t selected_estimated_reclaim_bytes,
    CleanupBatchExecutor executor,
    CleanupBatchEventSink event_sink,
    std::stop_token stop_token = {});

} // namespace everytwins
