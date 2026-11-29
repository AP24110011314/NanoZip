#pragma once

#include "nanozip/errors.hpp"

#include <cstdint>
#include <vector>

namespace nanozip {

class RleCodec {
public:
    [[nodiscard]] static std::vector<uint8_t> encode(const uint8_t* data, std::size_t len);
    [[nodiscard]] static std::vector<uint8_t> encode(const std::vector<uint8_t>& data);

    [[nodiscard]] static Result<std::vector<uint8_t>> decode(const uint8_t* data, std::size_t len,
                                                             uint64_t max_output_bytes);
    [[nodiscard]] static Result<std::vector<uint8_t>> decode(const std::vector<uint8_t>& data,
                                                             uint64_t max_output_bytes);
};

}  // namespace nanozip
