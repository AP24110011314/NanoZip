#include "nanozip/lz77h.hpp"

#include "nanozip/bitio.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <queue>

namespace nanozip {

namespace {

constexpr std::array<uint16_t, 29> kLenBase = {
    3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
    31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
constexpr std::array<uint8_t, 29> kLenExtra = {
    0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};

constexpr std::array<uint16_t, 30> kDistBase = {
    1,   2,   3,    4,    5,    7,    9,    13,   17,   25,   33,   49,    65,    97,    129,
    193, 257, 385,  513,  769,  1025, 1537, 2049, 3073, 4097, 6145, 8193,  12289, 16385, 24577};
constexpr std::array<uint8_t, 30> kDistExtra = {
    0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

uint16_t length_to_sym(std::size_t len, uint16_t& extra_val, uint8_t& extra_bits) noexcept {
    for (std::size_t i = 0; i < kLenBase.size(); ++i) {
        const std::size_t span = std::size_t{1} << kLenExtra[i];
        if (len >= kLenBase[i] && len < kLenBase[i] + span) {
            extra_bits = kLenExtra[i];
            extra_val = static_cast<uint16_t>(len - kLenBase[i]);
            return static_cast<uint16_t>(257 + i);
        }
    }
    extra_bits = 0;
    extra_val = 0;
    return 285;
}

uint8_t dist_to_sym(std::size_t dist, uint16_t& extra_val, uint8_t& extra_bits) noexcept {
    for (std::size_t i = 0; i < kDistBase.size(); ++i) {
        const std::size_t span = std::size_t{1} << kDistExtra[i];
        if (dist >= kDistBase[i] && dist < kDistBase[i] + span) {
            extra_bits = kDistExtra[i];
            extra_val = static_cast<uint16_t>(dist - kDistBase[i]);
            return static_cast<uint8_t>(i);
        }
    }
    extra_bits = 13;
    extra_val = static_cast<uint16_t>(dist - 24577);
    return 29;
}

// Package-merge length limiting (max 15 bits) for any alphabet size N.
std::vector<uint8_t> build_limited_lengths_n(const std::vector<uint64_t>& counts,
                                             uint8_t max_bits) {
    const std::size_t n_syms = counts.size();
    std::vector<uint8_t> lengths(n_syms, 0);

    struct Leaf {
        uint64_t w;
        uint16_t sym;
    };
    std::vector<Leaf> leaves;
    for (std::size_t s = 0; s < n_syms; ++s) {
        if (counts[s] > 0) {
            leaves.push_back(Leaf{counts[s], static_cast<uint16_t>(s)});
        }
    }
    if (leaves.empty()) {
        return lengths;
    }
    if (leaves.size() == 1) {
        lengths[leaves[0].sym] = 1;
        return lengths;
    }

    std::sort(leaves.begin(), leaves.end(), [](const Leaf& a, const Leaf& b) {
        if (a.w != b.w) {
            return a.w < b.w;
        }
        return a.sym < b.sym;
    });

    struct PkgNode {
        uint64_t w = 0;
        int32_t sym = -1;
        int32_t left = -1;
        int32_t right = -1;
    };

    std::vector<PkgNode> pool;
    pool.reserve(static_cast<std::size_t>(max_bits) * leaves.size() * 2 + leaves.size());
    std::vector<int32_t> current;

    for (uint8_t level = 0; level < max_bits; ++level) {
        std::vector<int32_t> packages;
        packages.reserve(current.size() / 2);
        for (std::size_t i = 0; i + 1 < current.size(); i += 2) {
            const int32_t l_idx = current[i];
            const int32_t r_idx = current[i + 1];
            const uint64_t sum = pool[static_cast<std::size_t>(l_idx)].w +
                                 pool[static_cast<std::size_t>(r_idx)].w;
            const int32_t idx = static_cast<int32_t>(pool.size());
            pool.push_back(PkgNode{sum, -1, l_idx, r_idx});
            packages.push_back(idx);
        }

        std::vector<int32_t> next;
        next.reserve(leaves.size() + packages.size());
        std::size_t li = 0;
        std::size_t pi = 0;
        while (li < leaves.size() || pi < packages.size()) {
            const bool take_leaf =
                (pi == packages.size()) ||
                (li < leaves.size() &&
                 leaves[li].w <= pool[static_cast<std::size_t>(packages[pi])].w);
            if (take_leaf) {
                const int32_t idx = static_cast<int32_t>(pool.size());
                pool.push_back(PkgNode{leaves[li].w, leaves[li].sym, -1, -1});
                next.push_back(idx);
                ++li;
            } else {
                next.push_back(packages[pi++]);
            }
        }
        current = std::move(next);
    }

    const std::size_t take_count = 2 * leaves.size() - 2;
    std::vector<int32_t> stack;
    stack.reserve(take_count * 4);
    for (std::size_t i = 0; i < take_count && i < current.size(); ++i) {
        stack.push_back(current[i]);
    }
    while (!stack.empty()) {
        const int32_t idx = stack.back();
        stack.pop_back();
        const PkgNode& node = pool[static_cast<std::size_t>(idx)];
        if (node.sym >= 0) {
            ++lengths[static_cast<std::size_t>(node.sym)];
        } else {
            if (node.left >= 0) {
                stack.push_back(node.left);
            }
            if (node.right >= 0) {
                stack.push_back(node.right);
            }
        }
    }
    return lengths;
}

struct SymCode {
    uint32_t code = 0;
    uint8_t len = 0;
};

struct FastTableN {
    uint16_t unique_syms = 0;
    uint16_t single_sym = 0;
    uint8_t lookup_bits = 0;
    struct Entry {
        uint16_t sym = 0;
        uint8_t len = 0;
    };
    std::vector<Entry> table;
};

bool check_kraft_n(const std::vector<uint8_t>& lengths, uint16_t& non_zero, uint8_t& max_len) {
    non_zero = 0;
    max_len = 0;
    for (uint8_t l : lengths) {
        if (l > 15) {
            return false;
        }
        if (l > 0) {
            ++non_zero;
            max_len = std::max(max_len, l);
        }
    }
    if (non_zero == 0) {
        return true;
    }
    if (non_zero == 1) {
        return max_len == 1;
    }
    const uint32_t target = 1U << max_len;
    uint32_t sum = 0;
    for (uint8_t l : lengths) {
        if (l > 0) {
            sum += 1U << (max_len - l);
        }
    }
    return sum == target;
}

Result<std::vector<SymCode>> build_canonical_n(const std::vector<uint8_t>& lengths) {
    uint16_t non_zero = 0;
    uint8_t max_len = 0;
    if (!check_kraft_n(lengths, non_zero, max_len)) {
        return Result<std::vector<SymCode>>::failure(ErrorCode::DataCorrupt,
                                                     "Invalid LZ77h Huffman code lengths");
    }
    std::vector<SymCode> codes(lengths.size());
    if (non_zero == 0) {
        return Result<std::vector<SymCode>>::success(std::move(codes));
    }

    struct Item {
        uint8_t len;
        uint16_t sym;
    };
    std::vector<Item> items;
    items.reserve(non_zero);
    for (std::size_t s = 0; s < lengths.size(); ++s) {
        if (lengths[s] > 0) {
            items.push_back(Item{lengths[s], static_cast<uint16_t>(s)});
        }
    }
    if (items.size() == 1) {
        codes[items[0].sym] = SymCode{0, 1};
        return Result<std::vector<SymCode>>::success(std::move(codes));
    }

    std::sort(items.begin(), items.end(), [](const Item& a, const Item& b) {
        if (a.len != b.len) {
            return a.len < b.len;
        }
        return a.sym < b.sym;
    });

    uint32_t code = 0;
    uint8_t prev_len = items[0].len;
    codes[items[0].sym] = SymCode{code, prev_len};
    for (std::size_t i = 1; i < items.size(); ++i) {
        const uint8_t len = items[i].len;
        code = (code + 1U) << (len - prev_len);
        codes[items[i].sym] = SymCode{code, len};
        prev_len = len;
    }
    return Result<std::vector<SymCode>>::success(std::move(codes));
}

Result<FastTableN> build_decode_n(const std::vector<uint8_t>& lengths) {
    uint16_t non_zero = 0;
    uint8_t max_len = 0;
    if (!check_kraft_n(lengths, non_zero, max_len)) {
        return Result<FastTableN>::failure(ErrorCode::DataCorrupt,
                                           "Invalid LZ77h Huffman table (Kraft mismatch)");
    }
    auto codes_res = build_canonical_n(lengths);
    if (!codes_res.ok()) {
        return Result<FastTableN>::failure(codes_res.error());
    }
    const auto& codes = codes_res.value();

    FastTableN dt;
    dt.unique_syms = non_zero;
    if (non_zero == 0) {
        return Result<FastTableN>::success(std::move(dt));
    }
    if (non_zero == 1) {
        for (std::size_t s = 0; s < lengths.size(); ++s) {
            if (lengths[s] > 0) {
                dt.single_sym = static_cast<uint16_t>(s);
                break;
            }
        }
        dt.lookup_bits = 1;
        return Result<FastTableN>::success(std::move(dt));
    }

    dt.lookup_bits = max_len;
    dt.table.resize(std::size_t{1} << dt.lookup_bits);
    for (std::size_t s = 0; s < lengths.size(); ++s) {
        const uint8_t len = lengths[s];
        if (len == 0) {
            continue;
        }
        const uint32_t code = codes[s].code;
        const uint8_t shift = static_cast<uint8_t>(dt.lookup_bits - len);
        const std::size_t start = static_cast<std::size_t>(code << shift);
        const std::size_t count = std::size_t{1} << shift;
        for (std::size_t idx = start; idx < start + count; ++idx) {
            dt.table[idx] = FastTableN::Entry{static_cast<uint16_t>(s), len};
        }
    }
    return Result<FastTableN>::success(std::move(dt));
}

Result<uint16_t> read_symbol_n(BitReader& reader, const FastTableN& dt) {
    if (dt.unique_syms == 0) {
        return Result<uint16_t>::failure(ErrorCode::DataCorrupt, "Empty Huffman table");
    }
    if (dt.unique_syms == 1) {
        uint8_t bit = 0;
        if (!reader.read_bit(bit)) {
            return Result<uint16_t>::failure(ErrorCode::Truncated, "Truncated single-symbol code");
        }
        if (bit != 0) {
            return Result<uint16_t>::failure(ErrorCode::DataCorrupt, "Corrupt single-symbol code");
        }
        return Result<uint16_t>::success(dt.single_sym);
    }

    const uint64_t rem = reader.bits_remaining();
    if (rem == 0) {
        return Result<uint16_t>::failure(ErrorCode::Truncated, "Unexpected end of LZ77h stream");
    }
    const uint32_t bits = reader.peek_bits(dt.lookup_bits);
    const auto entry = dt.table[bits];
    if (entry.len == 0) {
        return Result<uint16_t>::failure(ErrorCode::DataCorrupt, "Invalid LZ77h code");
    }
    if (entry.len > rem) {
        return Result<uint16_t>::failure(ErrorCode::Truncated, "LZ77h stream truncated mid-code");
    }
    reader.consume_bits(entry.len);
    return Result<uint16_t>::success(entry.sym);
}

void put_u16_le(std::vector<uint8_t>& dst, uint16_t v) {
    dst.push_back(static_cast<uint8_t>(v & 0xFFU));
    dst.push_back(static_cast<uint8_t>((v >> 8U) & 0xFFU));
}

void put_u32_le(std::vector<uint8_t>& dst, uint32_t v) {
    for (int i = 0; i < 4; ++i) {
        dst.push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xFFU));
    }
}

uint16_t get_u16_le(const uint8_t* p) noexcept {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8U);
}

uint32_t get_u32_le(const uint8_t* p) noexcept {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8U) |
           (static_cast<uint32_t>(p[2]) << 16U) | (static_cast<uint32_t>(p[3]) << 24U);
}

}  // namespace

std::vector<uint8_t> Lz77hCodec::encode_block(const uint8_t* data, std::size_t len) {
    struct Token {
        uint16_t litlen = 0;
        uint16_t len_extra = 0;
        uint8_t len_extra_bits = 0;
        bool is_match = false;
        uint8_t dist_sym = 0;
        uint16_t dist_extra = 0;
        uint8_t dist_extra_bits = 0;
    };

    std::vector<Token> tokens;
    tokens.reserve(len);

    std::vector<uint64_t> litlen_counts(kLitLenAlphabet, 0);
    std::vector<uint64_t> dist_counts(kDistAlphabet, 0);

    constexpr std::size_t kHashSize = 32768;
    constexpr std::size_t kMaxChain = 32;
    std::vector<int32_t> head(kHashSize, -1);
    std::vector<int32_t> prev(kWindowSize, -1);

    auto hash3 = [&](std::size_t p) -> std::size_t {
        return ((static_cast<std::size_t>(data[p]) << 10U) ^
                (static_cast<std::size_t>(data[p + 1]) << 5U) ^
                static_cast<std::size_t>(data[p + 2])) &
               (kHashSize - 1U);
    };

    auto insert_hash = [&](std::size_t p) {
        if (p + 2 >= len) {
            return;
        }
        const std::size_t h = hash3(p);
        prev[p & (kWindowSize - 1U)] = head[h];
        head[h] = static_cast<int32_t>(p);
    };

    std::size_t pos = 0;
    while (pos < len) {
        std::size_t best_len = 0;
        std::size_t best_dist = 0;

        if (pos + kMinMatch <= len) {
            const std::size_t h = hash3(pos);
            int32_t cand = head[h];
            std::size_t chain = 0;
            const std::size_t min_pos = (pos > kWindowSize) ? (pos - kWindowSize) : 0;

            while (cand >= 0 && static_cast<std::size_t>(cand) >= min_pos && chain < kMaxChain) {
                const std::size_t cpos = static_cast<std::size_t>(cand);
                const std::size_t max_l = std::min(kMaxMatch, len - pos);
                if (best_len < max_l && data[cpos + best_len] == data[pos + best_len]) {
                    std::size_t ml = 0;
                    while (ml < max_l && data[cpos + ml] == data[pos + ml]) {
                        ++ml;
                    }
                    if (ml >= kMinMatch && ml > best_len) {
                        best_len = ml;
                        best_dist = pos - cpos;
                        if (best_len == kMaxMatch) {
                            break;
                        }
                    }
                }
                cand = prev[cpos & (kWindowSize - 1U)];
                ++chain;
            }
        }

        if (best_len >= kMinMatch) {
            Token tok;
            tok.litlen = length_to_sym(best_len, tok.len_extra, tok.len_extra_bits);
            tok.is_match = true;
            tok.dist_sym = dist_to_sym(best_dist, tok.dist_extra, tok.dist_extra_bits);
            ++litlen_counts[tok.litlen];
            ++dist_counts[tok.dist_sym];
            tokens.push_back(tok);

            for (std::size_t k = 0; k < best_len; ++k) {
                insert_hash(pos + k);
            }
            pos += best_len;
        } else {
            Token tok;
            tok.litlen = data[pos];
            ++litlen_counts[tok.litlen];
            tokens.push_back(tok);
            insert_hash(pos);
            ++pos;
        }
    }

    const auto litlen_lengths = build_limited_lengths_n(litlen_counts, 15);
    const auto dist_lengths = build_limited_lengths_n(dist_counts, 15);
    const auto litlen_codes = build_canonical_n(litlen_lengths).value();
    const auto dist_codes = build_canonical_n(dist_lengths).value();

    BitWriter writer;
    for (const auto& t : tokens) {
        const auto& lc = litlen_codes[t.litlen];
        writer.write_bits(lc.code, lc.len);
        if (t.is_match) {
            if (t.len_extra_bits > 0) {
                writer.write_bits(t.len_extra, t.len_extra_bits);
            }
            const auto& dc = dist_codes[t.dist_sym];
            writer.write_bits(dc.code, dc.len);
            if (t.dist_extra_bits > 0) {
                writer.write_bits(t.dist_extra, t.dist_extra_bits);
            }
        }
    }
    writer.flush();

    std::vector<uint8_t> payload;
    // Serialize litlen table (dense = 143B vs sparse = 2 + 3*count)
    uint16_t lit_active = 0;
    for (uint8_t l : litlen_lengths) {
        if (l > 0) {
            ++lit_active;
        }
    }
    if (2U + 3U * lit_active < 143U) {
        payload.push_back(1);  // sparse
        put_u16_le(payload, lit_active);
        for (uint16_t s = 0; s < kLitLenAlphabet; ++s) {
            if (litlen_lengths[s] > 0) {
                put_u16_le(payload, s);
                payload.push_back(litlen_lengths[s]);
            }
        }
    } else {
        payload.push_back(0);  // dense 143 bytes
        for (std::size_t i = 0; i < kLitLenAlphabet; i += 2) {
            const uint8_t hi = litlen_lengths[i];
            const uint8_t lo = litlen_lengths[i + 1];
            payload.push_back(static_cast<uint8_t>((hi << 4U) | (lo & 0x0FU)));
        }
    }

    // Serialize dist table (dense = 15B vs sparse = 1 + 2*count)
    uint8_t dist_active = 0;
    for (uint8_t l : dist_lengths) {
        if (l > 0) {
            ++dist_active;
        }
    }
    if (1U + 2U * dist_active < 15U) {
        payload.push_back(1);  // sparse
        payload.push_back(dist_active);
        for (uint8_t s = 0; s < kDistAlphabet; ++s) {
            if (dist_lengths[s] > 0) {
                payload.push_back(s);
                payload.push_back(dist_lengths[s]);
            }
        }
    } else {
        payload.push_back(0);  // dense 15 bytes
        for (std::size_t i = 0; i < kDistAlphabet; i += 2) {
            const uint8_t hi = dist_lengths[i];
            const uint8_t lo = dist_lengths[i + 1];
            payload.push_back(static_cast<uint8_t>((hi << 4U) | (lo & 0x0FU)));
        }
    }

    put_u32_le(payload, static_cast<uint32_t>(writer.bit_count()));
    const auto& packed = writer.bytes();
    payload.insert(payload.end(), packed.begin(), packed.end());
    return payload;
}

Result<std::vector<uint8_t>> Lz77hCodec::decode_block(const uint8_t* payload,
                                                      std::size_t payload_len, uint32_t raw_len) {
    if (raw_len == 0) {
        return Result<std::vector<uint8_t>>::failure(ErrorCode::DataCorrupt,
                                                     "Empty lz77h block");
    }

    std::size_t pos = 0;
    if (pos >= payload_len) {
        return Result<std::vector<uint8_t>>::failure(ErrorCode::DataCorrupt,
                                                     "Truncated lz77h litlen mode");
    }

    std::vector<uint8_t> litlen_lengths(kLitLenAlphabet, 0);
    const uint8_t lit_mode = payload[pos++];
    if (lit_mode == 0) {
        if (pos + 143 > payload_len) {
            return Result<std::vector<uint8_t>>::failure(ErrorCode::DataCorrupt,
                                                         "Truncated dense litlen table");
        }
        for (std::size_t i = 0; i < 143; ++i) {
            const uint8_t b = payload[pos + i];
            litlen_lengths[2 * i] = static_cast<uint8_t>((b >> 4U) & 0x0FU);
            litlen_lengths[2 * i + 1] = static_cast<uint8_t>(b & 0x0FU);
        }
        pos += 143;
    } else if (lit_mode == 1) {
        if (pos + 2 > payload_len) {
            return Result<std::vector<uint8_t>>::failure(ErrorCode::DataCorrupt,
                                                         "Truncated sparse litlen count");
        }
        const uint16_t count = get_u16_le(payload + pos);
        pos += 2;
        if (count == 0 || count > kLitLenAlphabet ||
            pos + static_cast<std::size_t>(count) * 3 > payload_len) {
            return Result<std::vector<uint8_t>>::failure(ErrorCode::DataCorrupt,
                                                         "Invalid sparse litlen table");
        }
        for (uint16_t i = 0; i < count; ++i) {
            const uint16_t sym = get_u16_le(payload + pos);
            const uint8_t len = payload[pos + 2];
            pos += 3;
            if (sym >= kLitLenAlphabet || sym == 256 || len == 0 || len > 15 ||
                litlen_lengths[sym] != 0) {
                return Result<std::vector<uint8_t>>::failure(ErrorCode::DataCorrupt,
                                                             "Invalid litlen symbol entry");
            }
            litlen_lengths[sym] = len;
        }
    } else {
        return Result<std::vector<uint8_t>>::failure(ErrorCode::DataCorrupt,
                                                     "Unknown litlen table mode");
    }

    if (pos >= payload_len) {
        return Result<std::vector<uint8_t>>::failure(ErrorCode::DataCorrupt,
                                                     "Truncated lz77h dist mode");
    }

    std::vector<uint8_t> dist_lengths(kDistAlphabet, 0);
    const uint8_t dist_mode = payload[pos++];
    if (dist_mode == 0) {
        if (pos + 15 > payload_len) {
            return Result<std::vector<uint8_t>>::failure(ErrorCode::DataCorrupt,
                                                         "Truncated dense dist table");
        }
        for (std::size_t i = 0; i < 15; ++i) {
            const uint8_t b = payload[pos + i];
            dist_lengths[2 * i] = static_cast<uint8_t>((b >> 4U) & 0x0FU);
            dist_lengths[2 * i + 1] = static_cast<uint8_t>(b & 0x0FU);
        }
        pos += 15;
    } else if (dist_mode == 1) {
        if (pos + 1 > payload_len) {
            return Result<std::vector<uint8_t>>::failure(ErrorCode::DataCorrupt,
                                                         "Truncated sparse dist count");
        }
        const uint8_t count = payload[pos++];
        if (count > kDistAlphabet || pos + static_cast<std::size_t>(count) * 2 > payload_len) {
            return Result<std::vector<uint8_t>>::failure(ErrorCode::DataCorrupt,
                                                         "Invalid sparse dist table");
        }
        for (uint8_t i = 0; i < count; ++i) {
            const uint8_t sym = payload[pos++];
            const uint8_t len = payload[pos++];
            if (sym >= kDistAlphabet || len == 0 || len > 15 || dist_lengths[sym] != 0) {
                return Result<std::vector<uint8_t>>::failure(ErrorCode::DataCorrupt,
                                                             "Invalid dist symbol entry");
            }
            dist_lengths[sym] = len;
        }
    } else {
        return Result<std::vector<uint8_t>>::failure(ErrorCode::DataCorrupt,
                                                     "Unknown dist table mode");
    }

    if (pos + 4 > payload_len) {
        return Result<std::vector<uint8_t>>::failure(ErrorCode::DataCorrupt,
                                                     "Truncated lz77h bit count");
    }
    const uint32_t bit_count = get_u32_le(payload + pos);
    pos += 4;
    const std::size_t packed_bytes = (static_cast<std::size_t>(bit_count) + 7U) / 8U;
    if (pos + packed_bytes != payload_len) {
        return Result<std::vector<uint8_t>>::failure(ErrorCode::DataCorrupt,
                                                     "lz77h payload length mismatches bit count");
    }

    auto lit_dt_res = build_decode_n(litlen_lengths);
    if (!lit_dt_res.ok()) {
        return Result<std::vector<uint8_t>>::failure(lit_dt_res.error());
    }
    auto dist_dt_res = build_decode_n(dist_lengths);
    if (!dist_dt_res.ok()) {
        return Result<std::vector<uint8_t>>::failure(dist_dt_res.error());
    }
    const FastTableN& lit_dt = lit_dt_res.value();
    const FastTableN& dist_dt = dist_dt_res.value();

    BitReader reader(payload + pos, packed_bytes, bit_count);
    std::vector<uint8_t> out;
    out.reserve(raw_len);

    auto read_extra = [&](uint8_t nbits, uint32_t& val) -> bool {
        val = 0;
        if (nbits == 0) {
            return true;
        }
        if (reader.bits_remaining() < nbits) {
            return false;
        }
        val = reader.peek_bits(nbits);
        reader.consume_bits(nbits);
        return true;
    };

    while (out.size() < raw_len) {
        const auto sym_res = read_symbol_n(reader, lit_dt);
        if (!sym_res.ok()) {
            return Result<std::vector<uint8_t>>::failure(sym_res.error());
        }
        const uint16_t sym = sym_res.value();
        if (sym < 256) {
            out.push_back(static_cast<uint8_t>(sym));
            continue;
        }
        if (sym == 256 || sym >= kLitLenAlphabet) {
            return Result<std::vector<uint8_t>>::failure(ErrorCode::DataCorrupt,
                                                         "Invalid lz77h length symbol");
        }

        const std::size_t li = sym - 257U;
        uint32_t len_ex = 0;
        if (!read_extra(kLenExtra[li], len_ex)) {
            return Result<std::vector<uint8_t>>::failure(ErrorCode::Truncated,
                                                         "Truncated match length extra bits");
        }
        const std::size_t match_len = kLenBase[li] + len_ex;

        const auto d_res = read_symbol_n(reader, dist_dt);
        if (!d_res.ok()) {
            return Result<std::vector<uint8_t>>::failure(d_res.error());
        }
        const uint16_t dsym = d_res.value();
        if (dsym >= kDistAlphabet) {
            return Result<std::vector<uint8_t>>::failure(ErrorCode::DataCorrupt,
                                                         "Invalid distance symbol");
        }
        uint32_t dist_ex = 0;
        if (!read_extra(kDistExtra[dsym], dist_ex)) {
            return Result<std::vector<uint8_t>>::failure(ErrorCode::Truncated,
                                                         "Truncated match distance extra bits");
        }
        const std::size_t dist = kDistBase[dsym] + dist_ex;

        if (dist == 0 || dist > out.size() || out.size() + match_len > raw_len) {
            return Result<std::vector<uint8_t>>::failure(ErrorCode::DataCorrupt,
                                                         "Invalid LZ77 backreference bounds");
        }

        for (std::size_t k = 0; k < match_len; ++k) {
            out.push_back(out[out.size() - dist]);
        }
    }

    if (reader.bits_remaining() != 0) {
        return Result<std::vector<uint8_t>>::failure(ErrorCode::DataCorrupt,
                                                     "Unexpected trailing bits in lz77h block");
    }

    return Result<std::vector<uint8_t>>::success(std::move(out));
}

}  // namespace nanozip
