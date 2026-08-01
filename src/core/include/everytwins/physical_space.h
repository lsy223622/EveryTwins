#pragma once

#include "everytwins/scan_session.h"

#include <cstdint>
#include <map>
#include <vector>

namespace everytwins {

// All values are derived from the final identities captured on confirmed file
// handles. A false complete flag means no space number is safe to display.
struct PhysicalSpaceEstimate final {
    bool complete{};
    std::uint64_t distinct_physical_file_count{};
    std::uint64_t allocated_bytes{};
    std::uint64_t reclaimable_bytes{};
    std::map<std::uint64_t, std::uint64_t> reclaimable_bytes_by_volume{};
};

// Assumes every deletable path in this confirmed duplicate group is selected
// except one retained physical copy. A physical file contributes only if the
// group contains all of its hard links.
[[nodiscard]] PhysicalSpaceEstimate EstimateMaximumReclaimableSpace(
    const DuplicateGroup& group);

// Uses selected path indices. A physical file contributes only when every one
// of its links will be removed by that selection; paths outside the group are
// represented by FileIdentity::link_count and therefore make its contribution
// zero.
[[nodiscard]] PhysicalSpaceEstimate EstimateSelectedReclaimableSpace(
    const DuplicateGroup& group,
    const std::vector<std::size_t>& target_indices);

} // namespace everytwins
