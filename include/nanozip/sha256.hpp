#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace nanozip {

class Sha256 {
public:
    static constexpr std::size_t kDigestBytes = 32;

    Sha256() noexcept;
    void update(const uint8_t* data, std::size_t len) noexcept;
    void update(const std::vector<uint8_t>& data) noexcept;
    [[nodiscard]] std::array<uint8_t, kDigestBytes> final() noexcept;

    [[nodiscard]] static std::string hex(const uint8_t* data, std::size_t len);
    [[nodiscard]] static std::string hex(const std::vector<uint8_t>& data);
    [[nodiscard]] static std::string hex_file(const std::string& path);

private:
    void transform(const uint8_t block[64]) noexcept;

    uint32_t state_[8]{};
    uint64_t bit_len_ = 0;
    uint8_t buffer_[64]{};
    std::size_t buffer_len_ = 0;
};

}  // namespace nanozip
