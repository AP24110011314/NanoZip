#pragma once

#include "nanozip/bitio.hpp"
#include "nanozip/errors.hpp"
#include "nanozip/huffman.hpp"

#include <array>
#include <cstdint>
#include <vector>

namespace nanozip {

struct CanonicalCode {
    uint64_t code = 0;
    uint8_t length = 0;
};

using CodeTable = std::array<CanonicalCode, 256>;

struct DecodeEntry {
    uint8_t symbol = 0;
    uint8_t length = 0;
};

class DecodeTable {
public:
    static constexpr uint8_t kFastLookupMaxBits = 15;
    static constexpr uint8_t kMaxSupportedCodeBits = 62;

    [[nodiscard]] static Result<DecodeTable> build(const CodeLengths& lengths);

    [[nodiscard]] Result<std::vector<uint8_t>> decode(BitReader& reader, uint64_t orig_size) const;
    [[nodiscard]] Result<uint8_t> decode_one(BitReader& reader) const;

    [[nodiscard]] uint16_t unique_symbols() const noexcept { return unique_symbols_; }
    [[nodiscard]] uint8_t max_length() const noexcept { return max_length_; }
    [[nodiscard]] bool uses_fast_lookup() const noexcept { return lookup_bits_ > 0; }

private:
    uint16_t unique_symbols_ = 0;
    uint8_t single_symbol_ = 0;
    uint8_t max_length_ = 0;
    uint8_t lookup_bits_ = 0;
    std::vector<DecodeEntry> fast_table_;

    // Canonical walk fallback for max_length > kFastLookupMaxBits
    std::array<uint64_t, kMaxSupportedCodeBits + 2> first_code_{};
    std::array<uint16_t, kMaxSupportedCodeBits + 2> length_counts_{};
    std::array<uint16_t, kMaxSupportedCodeBits + 2> symbol_offsets_{};
    std::vector<uint8_t> sorted_symbols_;
};

class CanonicalCoder {
public:
    [[nodiscard]] static bool is_valid_kraft(const CodeLengths& lengths) noexcept;
    [[nodiscard]] static Result<CodeTable> build_codes(const CodeLengths& lengths);
};

}  // namespace nanozip
