#pragma once

#include "nanozip/analyzer.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace nanozip {

using CodeLengths = std::array<uint8_t, 256>;

struct HuffmanNode {
    uint64_t weight = 0;
    int16_t symbol = -1;        // 0..255 for leaf, -1 for internal
    uint16_t min_symbol = 256;  // smallest symbol in subtree for deterministic tie-breaking
    uint32_t order = 0;         // creation order for deterministic tie-breaking
    std::unique_ptr<HuffmanNode> left;
    std::unique_ptr<HuffmanNode> right;

    [[nodiscard]] bool is_leaf() const noexcept { return symbol >= 0; }
};

struct MergeStep {
    uint64_t left_weight = 0;
    int16_t left_symbol = -1;
    uint32_t left_id = 0;
    uint64_t right_weight = 0;
    int16_t right_symbol = -1;
    uint32_t right_id = 0;
    uint64_t merged_weight = 0;
    uint32_t merged_id = 0;
};

struct HuffmanTreeResult {
    std::unique_ptr<HuffmanNode> root;
    CodeLengths lengths{};
    std::vector<MergeStep> steps;
    uint16_t unique_symbols = 0;
    uint8_t max_length = 0;
};

class HuffmanBuilder {
public:
    static constexpr uint8_t kDefaultMaxCodeLength = 15;

    [[nodiscard]] static HuffmanTreeResult build(const Frequencies& freq);
    [[nodiscard]] static CodeLengths build_length_limited(
        const Frequencies& freq, uint8_t max_bits = kDefaultMaxCodeLength);
};

}  // namespace nanozip
