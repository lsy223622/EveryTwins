#include "everytwins/cleanup_batch.h"

#include "everytwins/physical_space.h"

#include <algorithm>
#include <unordered_map>
#include <utility>

namespace everytwins {
namespace {

[[nodiscard]] std::size_t RetainedPathIndex(const DuplicateGroup& group) {
    return static_cast<std::size_t>(std::min_element(
        group.files.begin(),
        group.files.end(),
        [](const FileMetadata& left, const FileMetadata& right) {
            return left.path.native() < right.path.native();
        }) - group.files.begin());
}

} // namespace

bool ApplyCleanupGroupSelection(
    const DuplicateGroup& group,
    const bool select,
    std::vector<bool>& checked) {
    if (checked.size() != group.files.size()) {
        return false;
    }
    std::fill(checked.begin(), checked.end(), select);
    if (select && !checked.empty()) {
        checked[RetainedPathIndex(group)] = false;
    }
    return true;
}

bool TrySetCleanupFileSelection(
    const DuplicateGroup& group,
    std::vector<bool>& checked,
    const std::size_t file_index,
    const bool selected) {
    if (checked.size() != group.files.size() || file_index >= checked.size()) {
        return false;
    }
    if (!selected) {
        checked[file_index] = false;
        return true;
    }
    if (checked[file_index]) {
        return true;
    }
    const std::size_t checked_count = static_cast<std::size_t>(std::count(
        checked.begin(),
        checked.end(),
        true));
    if (checked.size() < 2U || checked_count + 1U >= checked.size()) {
        return false;
    }
    checked[file_index] = true;
    return true;
}

std::vector<CleanupSelectionPlan> BuildCleanupSelectionPlans(
    const std::vector<std::shared_ptr<const DuplicateGroup>>& groups,
    const std::vector<std::vector<bool>>& checked) {
    std::vector<CleanupSelectionPlan> plans;
    if (groups.size() != checked.size()) {
        return plans;
    }
    const std::size_t count = groups.size();
    for (std::size_t group_index = 0U; group_index < count; ++group_index) {
        const std::shared_ptr<const DuplicateGroup>& group = groups[group_index];
        if (!group || checked[group_index].size() != group->files.size()) {
            continue;
        }
        if (std::none_of(
                checked[group_index].begin(),
                checked[group_index].end(),
                [](const bool value) { return value; })) {
            continue;
        }
        const auto retained_it = std::find(
            checked[group_index].begin(),
            checked[group_index].end(),
            false);
        if (retained_it == checked[group_index].end()) {
            continue;
        }

        CleanupSelectionPlan plan{};
        plan.group = group;
        plan.retained_index = static_cast<std::size_t>(
            retained_it - checked[group_index].begin());
        for (std::size_t file_index = 0U; file_index < checked[group_index].size(); ++file_index) {
            if (checked[group_index][file_index]) {
                plan.target_indices.push_back(file_index);
            }
        }
        if (!plan.target_indices.empty()) {
            plans.push_back(std::move(plan));
        }
    }
    return plans;
}

bool RemoveRecycledPathFromResults(
    std::vector<std::shared_ptr<const DuplicateGroup>>& groups,
    std::vector<bool>& expanded,
    std::vector<std::vector<bool>>& checked,
    const std::uint64_t group_id,
    const std::filesystem::path& path) {
    if (groups.size() != expanded.size() || groups.size() != checked.size()) {
        return false;
    }
    for (std::size_t group_index = 0U; group_index < groups.size(); ++group_index) {
        const std::shared_ptr<const DuplicateGroup>& original = groups[group_index];
        if (!original || original->id != group_id) {
            continue;
        }
        if (checked[group_index].size() != original->files.size()) {
            return false;
        }
        const auto file_it = std::find_if(
            original->files.begin(),
            original->files.end(),
            [&path](const FileMetadata& file) { return file.path == path; });
        if (file_it == original->files.end()) {
            return false;
        }
        const std::size_t file_index = static_cast<std::size_t>(file_it - original->files.begin());
        auto replacement = std::make_shared<DuplicateGroup>(*original);
        replacement->files.erase(
            replacement->files.begin() + static_cast<std::ptrdiff_t>(file_index));
        if (replacement->verified_identities.size() == original->files.size()) {
            replacement->verified_identities.erase(
                replacement->verified_identities.begin() + static_cast<std::ptrdiff_t>(file_index));
        }
        if (replacement->files.size() < 2U) {
            groups.erase(groups.begin() + static_cast<std::ptrdiff_t>(group_index));
            expanded.erase(expanded.begin() + static_cast<std::ptrdiff_t>(group_index));
            checked.erase(checked.begin() + static_cast<std::ptrdiff_t>(group_index));
        } else {
            groups[group_index] = std::move(replacement);
            checked[group_index].erase(
                checked[group_index].begin() + static_cast<std::ptrdiff_t>(file_index));
        }
        return true;
    }
    return false;
}

void RunCleanupBatch(
    std::vector<CleanupBatchWorkItem> work_items,
    std::wstring session_id,
    const std::uint64_t selected_estimated_reclaim_bytes,
    CleanupBatchExecutor executor,
    CleanupBatchEventSink event_sink,
    const std::stop_token stop_token) {
    std::size_t completed{};
    std::uint64_t remaining = selected_estimated_reclaim_bytes;
    std::unordered_map<std::uint64_t, std::vector<std::size_t>> pending_by_group;
    for (const CleanupBatchWorkItem& work : work_items) {
        pending_by_group[work.group_id].push_back(work.target_index);
    }

    for (const CleanupBatchWorkItem& work : work_items) {
        if (stop_token.stop_requested()) {
            break;
        }
        auto& pending_indices = pending_by_group[work.group_id];
        const PhysicalSpaceTransition transition = work.group
            ? EstimateSelectedReclaimableTransition(*work.group, pending_indices, work.target_index)
            : PhysicalSpaceTransition{};
        const bool physical_estimate_complete =
            transition.before.complete && transition.after.complete;
        if (transition.before.complete) {
            remaining = transition.before.reclaimable_bytes;
        }
        const std::uint64_t estimated_before = remaining;
        const std::uint64_t estimated_after = transition.after.complete
            ? transition.after.reclaimable_bytes
            : estimated_before;

        RecycleBinAuditContext audit_context{};
        audit_context.session_id = session_id;
        audit_context.verified_at = work.verified_at;
        audit_context.selected_estimated_reclaim_before_bytes = estimated_before;
        audit_context.selected_estimated_reclaim_after_bytes = estimated_after;
        RecycleBinCleanupResult result{};
        if (executor) {
            result = executor(work, audit_context, stop_token);
        } else {
            result.status = RecycleBinCleanupStatus::AuditFailure;
        }

        ++completed;
        CleanupBatchEvent event{};
        event.group_id = work.group_id;
        event.path = work.path;
        event.logical_size = work.logical_size;
        event.result = std::move(result);
        event.completed_count = completed;
        event.total_count = work_items.size();
        event.physical_estimate_complete = physical_estimate_complete;
        event.selected_estimated_reclaim_before_bytes = estimated_before;
        event.selected_estimated_reclaim_after_bytes = estimated_after;
        const bool recycled = event.result.Recycled();
        if (event_sink) {
            event_sink(std::move(event));
        }
        if (recycled) {
            const auto pending_it = std::find(
                pending_indices.begin(),
                pending_indices.end(),
                work.target_index);
            if (pending_it != pending_indices.end()) {
                pending_indices.erase(pending_it);
            }
            remaining = estimated_after;
        }
        if (stop_token.stop_requested()) {
            break;
        }
    }

    CleanupBatchEvent completed_event{};
    completed_event.completed = true;
    completed_event.completed_count = completed;
    completed_event.total_count = work_items.size();
    if (event_sink) {
        event_sink(std::move(completed_event));
    }
}

} // namespace everytwins
