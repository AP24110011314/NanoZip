#pragma once

#include "nanozip/errors.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <iosfwd>
#include <vector>

namespace nanozip {

struct Frequencies {
    std::array<uint64_t, 256> counts{};
    uint64_t total_bytes = 0;
    uint16_t unique_symbols = 0;
    double entropy = 0.0;
};

class Analyzer {
public:
    [[nodiscard]] static Frequencies analyze(const uint8_t* data, std::size_t size);
    [[nodiscard]] static Frequencies analyze(const std::vector<uint8_t>& data);
    [[nodiscard]] static Result<Frequencies> analyze_stream(std::istream& in);
    [[nodiscard]] static double compute_entropy(const std::array<uint64_t, 256>& counts,
                                                uint64_t total) noexcept;
};

}  // namespace nanozip
