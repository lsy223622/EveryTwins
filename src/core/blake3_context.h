#pragma once

#include <blake3.h>

#include <array>
#include <cstddef>
#include <cstdint>

namespace everytwins::internal {

class Blake3Context final {
public:
    Blake3Context() {
        ::blake3_hasher_init(&hasher_);
    }

    Blake3Context(const Blake3Context&) = delete;
    Blake3Context& operator=(const Blake3Context&) = delete;

    void Add(const void* data, const std::size_t byte_count) {
        ::blake3_hasher_update(&hasher_, data, byte_count);
    }

    [[nodiscard]] std::array<std::uint8_t, BLAKE3_OUT_LEN> Finish() const {
        std::array<std::uint8_t, BLAKE3_OUT_LEN> output{};
        ::blake3_hasher_finalize(&hasher_, output.data(), output.size());
        return output;
    }

private:
    blake3_hasher hasher_{};
};

} // namespace everytwins::internal
