#pragma once

#include <cstdint>
#include <filesystem>

namespace everytwins {

enum class StorageClass {
    LocalNoSeekPenalty,
    LocalSeekPenalty,
    Network,
    Unknown,
};

class StorageClassifier final {
public:
    [[nodiscard]] static StorageClass Classify(const std::filesystem::path& path);

    [[nodiscard]] static std::uint64_t FullReadThreshold(StorageClass storage_class) noexcept;
};

} // namespace everytwins
