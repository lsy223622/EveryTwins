#include "everytwins/candidate_scope.h"

#include "win32_internal.h"

#include <algorithm>
#include <string_view>

namespace everytwins {
namespace {

bool StartsWithOrdinalIgnoreCase(const std::wstring_view value, const std::wstring_view prefix) {
    return value.size() >= prefix.size() &&
           CompareStringOrdinal(
               value.data(),
               static_cast<int>(prefix.size()),
               prefix.data(),
               static_cast<int>(prefix.size()),
               TRUE) == CSTR_EQUAL;
}

std::wstring NormalizePathForComparison(const std::filesystem::path& input) {
    std::wstring value = input.lexically_normal().native();
    std::replace(value.begin(), value.end(), L'/', L'\\');

    while (value.size() > 3U && value.back() == L'\\') {
        value.pop_back();
    }

    return value;
}

bool IsPathWithin(const std::wstring_view candidate, const std::wstring_view root) {
    if (root.empty()) {
        return false;
    }
    if (detail::EqualsOrdinalIgnoreCase(candidate, root)) {
        return true;
    }
    if (!StartsWithOrdinalIgnoreCase(candidate, root)) {
        return false;
    }
    return root.back() == L'\\' ||
           (candidate.size() > root.size() && candidate[root.size()] == L'\\');
}

} // namespace

CandidateScope::CandidateScope(const QueryOptions& options) {
    include_paths_.reserve(options.include_paths.size());
    for (const auto& path : options.include_paths) {
        std::wstring normalized = NormalizePathForComparison(path);
        if (!normalized.empty()) {
            include_paths_.push_back(std::move(normalized));
        }
    }

    exclude_paths_.reserve(options.exclude_paths.size());
    for (const auto& path : options.exclude_paths) {
        std::wstring normalized = NormalizePathForComparison(path);
        if (!normalized.empty()) {
            exclude_paths_.push_back(std::move(normalized));
        }
    }
}

bool CandidateScope::IsInScope(const std::filesystem::path& candidate_path) const {
    const std::wstring candidate = NormalizePathForComparison(candidate_path);
    const bool included = include_paths_.empty() || std::any_of(
        include_paths_.begin(),
        include_paths_.end(),
        [&candidate](const std::wstring& root) { return IsPathWithin(candidate, root); });

    if (!included) {
        return false;
    }

    return std::none_of(
        exclude_paths_.begin(),
        exclude_paths_.end(),
        [&candidate](const std::wstring& root) { return IsPathWithin(candidate, root); });
}

} // namespace everytwins
