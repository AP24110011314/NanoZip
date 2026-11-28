#include "nanozip/crc32.hpp"

#include <array>

namespace nanozip {

namespace {

constexpr std::array<uint32_t, 256> make_crc32_table() noexcept {
    std::array<uint32_t, 256> table{};
    for (uint32_t i = 0; i < 256; ++i) {
        uint32_t c = i;
        for (int k = 0; k < 8; ++k) {
            if ((c & 1U) != 0U) {
                c = 0xEDB88320U ^ (c >> 1U);
            } else {
                c >>= 1U;
            }
        }
        table[i] = c;
    }
    return table;
}

constexpr auto kCrc32Table = make_crc32_table();

}  // namespace

uint32_t Crc32::update(uint32_t crc, const uint8_t* data, std::size_t len) noexcept {
    if (data == nullptr || len == 0) {
        return crc;
    }
    uint32_t c = ~crc;
    for (std::size_t i = 0; i < len; ++i) {
        c = kCrc32Table[(c ^ data[i]) & 0xFFU] ^ (c >> 8U);
    }
    return ~c;
}

uint32_t Crc32::compute(const uint8_t* data, std::size_t len) noexcept {
    return update(kInitial, data, len);
}

uint32_t Crc32::compute(const std::vector<uint8_t>& data) noexcept {
    return compute(data.data(), data.size());
}

}  // namespace nanozip
