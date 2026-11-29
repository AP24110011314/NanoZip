#pragma once

#include "nanozip/errors.hpp"

#include <cstdint>
#include <vector>

namespace nanozip {

class Lz77hCodec {
public:
    static constexpr std::size_t kWindowSize = 32768;
    static constexpr std::size_t kMinMatch = 3;
    static constexpr std::size_t kMaxMatch = 258;
    static constexpr std::size_t kLitLenAlphabet = 286;
    static constexpr std::size_t kDistAlphabet = 30;

    [[nodiscard]] static std::vector<uint8_t> encode_block(const uint8_t* data, std::size_t len);
    [[nodiscard]] static Result<std::vector<uint8_t>> decode_block(const uint8_t* payload,
                                                                   std::size_t payload_len,
                                                                   uint32_t raw_len);
};

}  // namespace nanozip
