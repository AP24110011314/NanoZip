#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace nanozip {

class Crc32 {
public:
    static constexpr uint32_t kInitial = 0U;

    [[nodiscard]] static uint32_t update(uint32_t crc, const uint8_t* data, std::size_t len) noexcept;
    [[nodiscard]] static uint32_t compute(const uint8_t* data, std::size_t len) noexcept;
    [[nodiscard]] static uint32_t compute(const std::vector<uint8_t>& data) noexcept;
};

}  // namespace nanozip
