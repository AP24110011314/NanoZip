#include "nanozip/crc32.hpp"

#include <array>

namespace nanozip {

namespace {

constexpr std::array<std::array<uint32_t, 256>, 8> make_crc32_tables() noexcept {
    std::array<std::array<uint32_t, 256>, 8> tables{};
    for (uint32_t i = 0; i < 256; ++i) {
        uint32_t c = i;
        for (int k = 0; k < 8; ++k) {
            c = ((c & 1U) != 0U) ? (0xEDB88320U ^ (c >> 1U)) : (c >> 1U);
        }
        tables[0][i] = c;
    }
    for (std::size_t t = 1; t < 8; ++t) {
        for (uint32_t i = 0; i < 256; ++i) {
            const uint32_t prev = tables[t - 1][i];
            tables[t][i] = tables[0][prev & 0xFFU] ^ (prev >> 8U);
        }
    }
    return tables;
}

constexpr auto kCrcTables = make_crc32_tables();

}  // namespace

uint32_t Crc32::update(uint32_t crc, const uint8_t* data, std::size_t len) noexcept {
    if (data == nullptr || len == 0) {
        return crc;
    }

    uint32_t c = ~crc;
    std::size_t i = 0;

    // Slicing-by-8 fast loop
    while (i + 8 <= len) {
        const uint32_t lo = static_cast<uint32_t>(data[i]) |
                            (static_cast<uint32_t>(data[i + 1]) << 8U) |
                            (static_cast<uint32_t>(data[i + 2]) << 16U) |
                            (static_cast<uint32_t>(data[i + 3]) << 24U);
        const uint32_t hi = static_cast<uint32_t>(data[i + 4]) |
                            (static_cast<uint32_t>(data[i + 5]) << 8U) |
                            (static_cast<uint32_t>(data[i + 6]) << 16U) |
                            (static_cast<uint32_t>(data[i + 7]) << 24U);
        c ^= lo;
        c = kCrcTables[7][c & 0xFFU] ^ kCrcTables[6][(c >> 8U) & 0xFFU] ^
            kCrcTables[5][(c >> 16U) & 0xFFU] ^ kCrcTables[4][(c >> 24U) & 0xFFU] ^
            kCrcTables[3][hi & 0xFFU] ^ kCrcTables[2][(hi >> 8U) & 0xFFU] ^
            kCrcTables[1][(hi >> 16U) & 0xFFU] ^ kCrcTables[0][(hi >> 24U) & 0xFFU];
        i += 8;
    }

    while (i < len) {
        c = kCrcTables[0][(c ^ data[i]) & 0xFFU] ^ (c >> 8U);
        ++i;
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
