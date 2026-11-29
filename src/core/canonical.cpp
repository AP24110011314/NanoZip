#include "nanozip/canonical.hpp"

#include <algorithm>
#include <utility>

namespace nanozip {

namespace {

struct SymLen {
    uint8_t length;
    uint8_t symbol;
};

}  // namespace

bool CanonicalCoder::is_valid_kraft(const CodeLengths& lengths) noexcept {
    uint16_t count = 0;
    uint8_t max_len = 0;
    for (uint8_t len : lengths) {
        if (len > 0) {
            if (len > DecodeTable::kMaxSupportedCodeBits) {
                return false;
            }
            ++count;
            max_len = std::max(max_len, len);
        }
    }
    if (count < 2) {
        return false;
    }

    // Exact integer check: sum_{len > 0} 2^(max_len - len) == 2^max_len
    const uint64_t target = 1ULL << max_len;
    uint64_t sum = 0;
    for (uint8_t len : lengths) {
        if (len == 0) {
            continue;
        }
        const uint64_t term = 1ULL << (max_len - len);
        if (term > target - sum) {
            return false;
        }
        sum += term;
    }
    return sum == target;
}

Result<CodeTable> CanonicalCoder::build_codes(const CodeLengths& lengths) {
    CodeTable table{};
    std::vector<SymLen> entries;
    entries.reserve(256);

    for (uint16_t sym = 0; sym < 256; ++sym) {
        const uint8_t len = lengths[sym];
        if (len > 0) {
            if (len > DecodeTable::kMaxSupportedCodeBits) {
                return Result<CodeTable>::failure(ErrorCode::DataCorrupt,
                                                  "Huffman code length exceeds maximum supported");
            }
            entries.push_back(SymLen{len, static_cast<uint8_t>(sym)});
        }
    }

    if (entries.empty()) {
        return Result<CodeTable>::success(table);
    }

    if (entries.size() == 1) {
        const uint8_t sym = entries[0].symbol;
        table[sym] = CanonicalCode{0ULL, 1};
        return Result<CodeTable>::success(table);
    }

    if (!is_valid_kraft(lengths)) {
        return Result<CodeTable>::failure(ErrorCode::DataCorrupt,
                                          "Invalid Huffman code lengths (Kraft inequality violated)");
    }

    std::sort(entries.begin(), entries.end(), [](const SymLen& a, const SymLen& b) {
        if (a.length != b.length) {
            return a.length < b.length;
        }
        return a.symbol < b.symbol;
    });

    uint64_t code = 0;
    uint8_t prev_len = entries[0].length;
    table[entries[0].symbol] = CanonicalCode{code, prev_len};

    for (std::size_t i = 1; i < entries.size(); ++i) {
        const uint8_t len = entries[i].length;
        code = (code + 1ULL) << (len - prev_len);
        table[entries[i].symbol] = CanonicalCode{code, len};
        prev_len = len;
    }

    return Result<CodeTable>::success(table);
}

Result<DecodeTable> DecodeTable::build(const CodeLengths& lengths) {
    DecodeTable dt;
    std::vector<SymLen> entries;
    entries.reserve(256);

    for (uint16_t sym = 0; sym < 256; ++sym) {
        const uint8_t len = lengths[sym];
        if (len > 0) {
            if (len > kMaxSupportedCodeBits) {
                return Result<DecodeTable>::failure(
                    ErrorCode::DataCorrupt, "Huffman code length exceeds maximum supported");
            }
            entries.push_back(SymLen{len, static_cast<uint8_t>(sym)});
            dt.max_length_ = std::max(dt.max_length_, len);
        }
    }

    dt.unique_symbols_ = static_cast<uint16_t>(entries.size());
    if (dt.unique_symbols_ == 0) {
        return Result<DecodeTable>::success(std::move(dt));
    }

    if (dt.unique_symbols_ == 1) {
        dt.single_symbol_ = entries[0].symbol;
        dt.max_length_ = 1;
        return Result<DecodeTable>::success(std::move(dt));
    }

    if (!CanonicalCoder::is_valid_kraft(lengths)) {
        return Result<DecodeTable>::failure(
            ErrorCode::DataCorrupt, "Invalid Huffman code lengths (Kraft inequality violated)");
    }

    std::sort(entries.begin(), entries.end(), [](const SymLen& a, const SymLen& b) {
        if (a.length != b.length) {
            return a.length < b.length;
        }
        return a.symbol < b.symbol;
    });

    auto codes_res = CanonicalCoder::build_codes(lengths);
    if (!codes_res.ok()) {
        return Result<DecodeTable>::failure(codes_res.error());
    }
    const auto& codes = codes_res.value();

    if (dt.max_length_ <= kFastLookupMaxBits) {
        dt.lookup_bits_ = dt.max_length_;
        const std::size_t table_size = std::size_t{1} << dt.lookup_bits_;
        dt.fast_table_.resize(table_size);

        for (const auto& entry : entries) {
            const uint64_t code = codes[entry.symbol].code;
            const uint8_t shift = static_cast<uint8_t>(dt.lookup_bits_ - entry.length);
            const std::size_t start = static_cast<std::size_t>(code << shift);
            const std::size_t count = std::size_t{1} << shift;
            for (std::size_t idx = start; idx < start + count; ++idx) {
                dt.fast_table_[idx] = DecodeEntry{entry.symbol, entry.length};
            }
        }
    } else {
        dt.sorted_symbols_.reserve(entries.size());
        for (const auto& entry : entries) {
            dt.sorted_symbols_.push_back(entry.symbol);
            ++dt.length_counts_[entry.length];
        }

        uint64_t code = 0;
        uint16_t offset = 0;
        for (uint8_t len = 1; len <= dt.max_length_; ++len) {
            dt.first_code_[len] = code;
            dt.symbol_offsets_[len] = offset;
            offset = static_cast<uint16_t>(offset + dt.length_counts_[len]);
            code = (code + dt.length_counts_[len]) << 1U;
        }
    }

    return Result<DecodeTable>::success(std::move(dt));
}

Result<std::vector<uint8_t>> DecodeTable::decode(BitReader& reader, uint64_t orig_size) const {
    if (orig_size == 0) {
        if (reader.bits_remaining() != 0) {
            return Result<std::vector<uint8_t>>::failure(ErrorCode::DataCorrupt,
                                                         "Unexpected bits for empty stream");
        }
        return Result<std::vector<uint8_t>>::success({});
    }

    if (unique_symbols_ == 0) {
        return Result<std::vector<uint8_t>>::failure(ErrorCode::DataCorrupt,
                                                     "Empty Huffman table for non-empty payload");
    }

    std::vector<uint8_t> out(static_cast<std::size_t>(orig_size));
    uint8_t* out_ptr = out.data();

    if (unique_symbols_ == 1) {
        if (reader.bits_remaining() < orig_size) {
            return Result<std::vector<uint8_t>>::failure(ErrorCode::Truncated,
                                                         "Stream truncated in single-symbol data");
        }
        if (reader.bits_remaining() > orig_size) {
            return Result<std::vector<uint8_t>>::failure(ErrorCode::DataCorrupt,
                                                         "Trailing bits in single-symbol data");
        }
        for (uint64_t i = 0; i < orig_size; ++i) {
            uint8_t bit = 0;
            if (!reader.read_bit(bit) || bit != 0) {
                return Result<std::vector<uint8_t>>::failure(ErrorCode::DataCorrupt,
                                                             "Corrupt bit in single-symbol data");
            }
            out_ptr[i] = single_symbol_;
        }
        return Result<std::vector<uint8_t>>::success(std::move(out));
    }

    if (lookup_bits_ > 0) {
        uint64_t i = 0;
        const uint8_t lbits = lookup_bits_;
        const uint32_t mask = (1U << lbits) - 1U;
        const DecodeEntry* table_ptr = fast_table_.data();

        // Fast path when at least 64 bits remain in the physical BitReader buffer.
        // We keep our own local bit buffer synced when entering/exiting the fast loop.
        if (reader.bit_position() == 0 && orig_size > 16 && reader.byte_len() >= 16) {
            const uint8_t* src = reader.data();
            const std::size_t byte_len = reader.byte_len();
            const uint64_t total_bits = reader.total_bits();
            std::size_t bpos = 0;
            uint64_t bbuf = 0;
            uint8_t bcnt = 0;
            uint64_t bits_consumed = 0;

            // Leave at least 8 bytes + lbits margin before switching to exact tail loop.
            const std::size_t safe_byte_limit = (byte_len > 8) ? (byte_len - 8) : 0;
            while (i < orig_size && bpos < safe_byte_limit) {
                while (bcnt <= 56) {
                    bbuf = (bbuf << 8) | static_cast<uint64_t>(src[bpos++]);
                    bcnt = static_cast<uint8_t>(bcnt + 8);
                }
                const uint32_t peek = static_cast<uint32_t>(bbuf >> (bcnt - lbits)) & mask;
                const DecodeEntry entry = table_ptr[peek];
                if (entry.length == 0 || bits_consumed + entry.length > total_bits) {
                    return Result<std::vector<uint8_t>>::failure(
                        ErrorCode::DataCorrupt, "Invalid Huffman code encountered");
                }
                out_ptr[i++] = entry.symbol;
                bcnt = static_cast<uint8_t>(bcnt - entry.length);
                bits_consumed += entry.length;
                if (bcnt == 0) {
                    bbuf = 0;
                } else {
                    bbuf &= (1ULL << bcnt) - 1ULL;
                }
            }

            // Reconstruct a fresh BitReader at the remaining byte/bit offset for the tail.
            const std::size_t tail_byte_start = static_cast<std::size_t>(bits_consumed / 8ULL);
            const uint8_t skip_bits = static_cast<uint8_t>(bits_consumed % 8ULL);
            const uint64_t tail_total_bits = (total_bits - bits_consumed) + skip_bits;
            BitReader tail_reader(src + tail_byte_start, byte_len - tail_byte_start,
                                  tail_total_bits);
            if (skip_bits > 0) {
                tail_reader.consume_bits(skip_bits);
            }

            while (i < orig_size) {
                const uint64_t rem = tail_reader.bits_remaining();
                if (rem == 0) {
                    return Result<std::vector<uint8_t>>::failure(
                        ErrorCode::Truncated, "Bitstream ended before expected symbol count");
                }
                const uint32_t bits = tail_reader.peek_bits(lbits);
                const DecodeEntry entry = table_ptr[bits];
                if (entry.length == 0) {
                    return Result<std::vector<uint8_t>>::failure(
                        ErrorCode::DataCorrupt, "Invalid Huffman code encountered");
                }
                if (entry.length > rem) {
                    return Result<std::vector<uint8_t>>::failure(
                        ErrorCode::Truncated, "Bitstream truncated mid-symbol");
                }
                tail_reader.consume_bits(entry.length);
                out_ptr[i++] = entry.symbol;
            }
            if (tail_reader.bits_remaining() != 0) {
                return Result<std::vector<uint8_t>>::failure(
                    ErrorCode::DataCorrupt, "Unexpected trailing bits after decode");
            }
            return Result<std::vector<uint8_t>>::success(std::move(out));
        }

        while (i < orig_size) {
            const uint64_t rem = reader.bits_remaining();
            if (rem == 0) {
                return Result<std::vector<uint8_t>>::failure(
                    ErrorCode::Truncated, "Bitstream ended before expected symbol count");
            }
            const uint32_t bits = reader.peek_bits(lbits);
            const DecodeEntry entry = table_ptr[bits];
            if (entry.length == 0) {
                return Result<std::vector<uint8_t>>::failure(ErrorCode::DataCorrupt,
                                                             "Invalid Huffman code encountered");
            }
            if (entry.length > rem) {
                return Result<std::vector<uint8_t>>::failure(
                    ErrorCode::Truncated, "Bitstream truncated mid-symbol");
            }
            reader.consume_bits(entry.length);
            out_ptr[i++] = entry.symbol;
        }
    } else {
        for (uint64_t i = 0; i < orig_size; ++i) {
            uint64_t code = 0;
            bool decoded = false;
            for (uint8_t len = 1; len <= max_length_; ++len) {
                uint8_t bit = 0;
                if (!reader.read_bit(bit)) {
                    return Result<std::vector<uint8_t>>::failure(
                        ErrorCode::Truncated, "Bitstream truncated mid-symbol");
                }
                code = (code << 1U) | bit;
                const uint16_t count = length_counts_[len];
                if (count > 0 && code >= first_code_[len] && code - first_code_[len] < count) {
                    const std::size_t idx =
                        symbol_offsets_[len] + static_cast<std::size_t>(code - first_code_[len]);
                    out_ptr[i] = sorted_symbols_[idx];
                    decoded = true;
                    break;
                }
            }
            if (!decoded) {
                return Result<std::vector<uint8_t>>::failure(ErrorCode::DataCorrupt,
                                                             "Invalid canonical code encountered");
            }
        }
    }

    if (reader.bits_remaining() != 0) {
        return Result<std::vector<uint8_t>>::failure(ErrorCode::DataCorrupt,
                                                     "Unexpected trailing bits after decode");
    }

    return Result<std::vector<uint8_t>>::success(std::move(out));
}

Result<uint8_t> DecodeTable::decode_one(BitReader& reader) const {
    if (unique_symbols_ == 0) {
        return Result<uint8_t>::failure(ErrorCode::DataCorrupt, "Empty Huffman table");
    }
    if (unique_symbols_ == 1) {
        uint8_t bit = 0;
        if (!reader.read_bit(bit)) {
            return Result<uint8_t>::failure(ErrorCode::Truncated,
                                            "Bitstream truncated in single-symbol data");
        }
        if (bit != 0) {
            return Result<uint8_t>::failure(ErrorCode::DataCorrupt,
                                            "Corrupt bit in single-symbol data");
        }
        return Result<uint8_t>::success(single_symbol_);
    }
    if (lookup_bits_ > 0) {
        const uint64_t rem = reader.bits_remaining();
        if (rem == 0) {
            return Result<uint8_t>::failure(ErrorCode::Truncated,
                                            "Bitstream ended unexpectedly");
        }
        const uint32_t bits = reader.peek_bits(lookup_bits_);
        const DecodeEntry entry = fast_table_[bits];
        if (entry.length == 0) {
            return Result<uint8_t>::failure(ErrorCode::DataCorrupt,
                                            "Invalid Huffman code encountered");
        }
        if (entry.length > rem) {
            return Result<uint8_t>::failure(ErrorCode::Truncated, "Bitstream truncated mid-symbol");
        }
        reader.consume_bits(entry.length);
        return Result<uint8_t>::success(entry.symbol);
    }
    uint64_t code = 0;
    for (uint8_t len = 1; len <= max_length_; ++len) {
        uint8_t bit = 0;
        if (!reader.read_bit(bit)) {
            return Result<uint8_t>::failure(ErrorCode::Truncated, "Bitstream truncated mid-symbol");
        }
        code = (code << 1U) | bit;
        const uint16_t count = length_counts_[len];
        if (count > 0 && code >= first_code_[len] && code - first_code_[len] < count) {
            const std::size_t idx =
                symbol_offsets_[len] + static_cast<std::size_t>(code - first_code_[len]);
            return Result<uint8_t>::success(sorted_symbols_[idx]);
        }
    }
    return Result<uint8_t>::failure(ErrorCode::DataCorrupt, "Invalid canonical code encountered");
}

}  // namespace nanozip
