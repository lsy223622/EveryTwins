#pragma once

#include "everytwins/everything_client.h"

#include <filesystem>
#include <string>
#include <vector>

namespace everytwins {

// Applies the exact include/exclude path boundaries to candidates returned by
// Everything. Matching is ordinal case-insensitive and treats a directory as
// a path component, so D:\\Photo does not include D:\\Photos.
class CandidateScope final {
public:
    explicit CandidateScope(const QueryOptions& options);

    [[nodiscard]] bool IsInScope(const std::filesystem::path& candidate_path) const;

private:
    std::vector<std::wstring> include_paths_{};
    std::vector<std::wstring> exclude_paths_{};
};

} // namespace everytwins
