#include "everytwins/physical_space.h"

#include <algorithm>
#include <array>
#include <limits>
#include <map>

namespace everytwins {
namespace {

struct PhysicalKey final {
    std::uint64_t volume_serial{};
    std::array<std::uint8_t, 16U> file_id{};

    [[nodiscard]] bool operator<(const PhysicalKey& other) const noexcept {
        return volume_serial != other.volume_serial
            ? volume_serial < other.volume_serial
            : file_id < other.file_id;
    }
};

struct PhysicalEntry final {
    FileIdentity identity{};
    std::size_t group_path_count{};
    std::size_t selected_path_count{};
};

[[nodiscard]] std::uint64_t SaturatingAdd(const std::uint64_t left, const std::uint64_t right) {
    const std::uint64_t maximum = (std::numeric_limits<std::uint64_t>::max)();
    return right > maximum - left ? maximum : left + right;
}

[[nodiscard]] bool IsContentConfirmed(const DuplicateGroup& group) {
    return group.verification == DuplicateVerification::FullBlake3 ||
           group.verification == DuplicateVerification::ByteForByte;
}

[[nodiscard]] PhysicalSpaceEstimate BuildEstimate(
    const DuplicateGroup& group,
    const std::vector<std::size_t>* selected_indices,
    const bool maximum_mode) {
    PhysicalSpaceEstimate result{};
    if (!IsContentConfirmed(group) || group.files.empty() ||
        group.verified_identities.size() != group.files.size()) {
        return result;
    }

    std::vector<bool> selected(group.files.size(), false);
    if (selected_indices != nullptr) {
        for (const std::size_t index : *selected_indices) {
            if (index >= selected.size()) {
                return result;
            }
            selected[index] = true;
        }
    }

    std::map<PhysicalKey, PhysicalEntry> physical_files;
    for (std::size_t index = 0U; index < group.verified_identities.size(); ++index) {
        const FileIdentity& identity = group.verified_identities[index];
        if (identity.link_count == 0U) {
            return {};
        }
        const PhysicalKey key{identity.volume_serial, identity.file_id};
        const auto [iterator, inserted] = physical_files.try_emplace(key, PhysicalEntry{identity, 0U, 0U});
        PhysicalEntry& entry = iterator->second;
        if (!inserted && (entry.identity.link_count != identity.link_count ||
                          entry.identity.allocation_size != identity.allocation_size)) {
            // The same FileId changed between verification handles, so a
            // physical-space estimate would be stale rather than conservative.
            return {};
        }
        ++entry.group_path_count;
        if (selected[index]) {
            ++entry.selected_path_count;
        }
    }

    result.complete = true;
    result.distinct_physical_file_count = physical_files.size();
    for (const auto& [key, entry] : physical_files) {
        static_cast<void>(key);
        result.allocated_bytes = SaturatingAdd(result.allocated_bytes, entry.identity.allocation_size);
    }

    std::vector<const PhysicalEntry*> maximum_reclaimable;
    for (const auto& [key, entry] : physical_files) {
        const bool removes_all_links = maximum_mode
            ? entry.group_path_count == entry.identity.link_count
            : entry.selected_path_count == entry.identity.link_count;
        if (!removes_all_links) {
            continue;
        }
        result.reclaimable_bytes = SaturatingAdd(result.reclaimable_bytes, entry.identity.allocation_size);
        result.reclaimable_bytes_by_volume[key.volume_serial] = SaturatingAdd(
            result.reclaimable_bytes_by_volume[key.volume_serial],
            entry.identity.allocation_size);
        maximum_reclaimable.push_back(&entry);
    }

    if (maximum_mode && maximum_reclaimable.size() == physical_files.size() && !maximum_reclaimable.empty()) {
        const PhysicalEntry* retained = *std::min_element(
            maximum_reclaimable.begin(),
            maximum_reclaimable.end(),
            [](const PhysicalEntry* left, const PhysicalEntry* right) {
                return left->identity.allocation_size < right->identity.allocation_size;
            });
        result.reclaimable_bytes -= retained->identity.allocation_size;
        std::uint64_t& volume_bytes = result.reclaimable_bytes_by_volume[retained->identity.volume_serial];
        volume_bytes -= retained->identity.allocation_size;
        if (volume_bytes == 0U) {
            result.reclaimable_bytes_by_volume.erase(retained->identity.volume_serial);
        }
    }
    return result;
}

} // namespace

PhysicalSpaceEstimate EstimateMaximumReclaimableSpace(const DuplicateGroup& group) {
    return BuildEstimate(group, nullptr, true);
}

PhysicalSpaceEstimate EstimateSelectedReclaimableSpace(
    const DuplicateGroup& group,
    const std::vector<std::size_t>& target_indices) {
    return BuildEstimate(group, &target_indices, false);
}

PhysicalSpaceTransition EstimateSelectedReclaimableTransition(
    const DuplicateGroup& group,
    const std::vector<std::size_t>& pending_indices,
    const std::size_t removed_index) {
    PhysicalSpaceTransition result{};
    result.before = EstimateSelectedReclaimableSpace(group, pending_indices);
    std::vector<std::size_t> after_indices = pending_indices;
    const auto iterator = std::find(after_indices.begin(), after_indices.end(), removed_index);
    if (iterator != after_indices.end()) {
        after_indices.erase(iterator);
    }
    result.after = EstimateSelectedReclaimableSpace(group, after_indices);
    return result;
}

} // namespace everytwins
