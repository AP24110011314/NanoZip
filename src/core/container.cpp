#include "nanozip/container.hpp"

#include "nanozip/analyzer.hpp"
#include "nanozip/bitio.hpp"
#include "nanozip/canonical.hpp"
#include "nanozip/crc32.hpp"
#include "nanozip/crypto.hpp"
#include "nanozip/huffman.hpp"
#include "nanozip/lz77h.hpp"
#include "nanozip/rle.hpp"
#include "nanozip/thread_pool.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <limits>
#include <optional>
#include <sstream>
#include <sys/stat.h>
#include <thread>

namespace nanozip {

namespace fs = std::filesystem;

namespace {

constexpr uint8_t kMagic[4] = {'N', 'Z', 'I', 'P'};
constexpr uint8_t kFooter[4] = {'N', 'Z', 'E', 'D'};

uint32_t resolve_threads(uint32_t requested) noexcept {
    if (requested > 0) {
        return requested;
    }
    const unsigned hw = std::thread::hardware_concurrency();
    return hw > 0 ? hw : 2U;
}

bool is_cancelled(const std::atomic<bool>* cancel) noexcept {
    return cancel != nullptr && cancel->load(std::memory_order_relaxed);
}

void report_progress(const ProgressCallback& cb, double pct, Stage stage) {
    if (cb) {
        cb(std::clamp(pct, 0.0, 100.0), stage);
    }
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

void put_u64_le(std::vector<uint8_t>& dst, uint64_t v) {
    for (int i = 0; i < 8; ++i) {
        dst.push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xFFULL));
    }
}

uint16_t get_u16_le(const uint8_t* p) noexcept {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8U);
}

uint32_t get_u32_le(const uint8_t* p) noexcept {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8U) |
           (static_cast<uint32_t>(p[2]) << 16U) | (static_cast<uint32_t>(p[3]) << 24U);
}

uint64_t get_u64_le(const uint8_t* p) noexcept {
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) {
        v |= static_cast<uint64_t>(p[i]) << (8 * i);
    }
    return v;
}

std::vector<uint8_t> serialize_header_with_crc(const NzipHeader& h) {
    std::vector<uint8_t> buf;
    buf.reserve(Container::kFixedHeaderBytes + (h.has_metadata ? (10 + h.filename.size()) : 0) + 4);

    buf.insert(buf.end(), kMagic, kMagic + 4);
    buf.push_back(h.version);
    buf.push_back(h.flags);
    buf.push_back(h.algo);
    buf.push_back(h.reserved);
    put_u64_le(buf, h.orig_size);
    put_u32_le(buf, h.block_size);
    put_u32_le(buf, h.block_count);
    put_u32_le(buf, h.orig_crc32);

    if (h.has_metadata) {
        const uint16_t name_len = static_cast<uint16_t>(
            std::min<std::size_t>(h.filename.size(), kMaxMetadataNameLen));
        put_u16_le(buf, name_len);
        buf.insert(buf.end(), h.filename.begin(), h.filename.begin() + name_len);
        put_u64_le(buf, static_cast<uint64_t>(h.mtime));
    }

    const uint32_t hcrc = Crc32::compute(buf);
    put_u32_le(buf, hcrc);
    return buf;
}

struct EncodedBlockOut {
    BlockType type = BlockType::Stored;
    uint32_t orig_len = 0;
    uint32_t raw_len = 0;
    std::vector<uint8_t> serialized;  // 9-byte block header + payload
    std::array<uint64_t, 256> counts{};
    uint32_t block_crc = 0;
    double weighted_bits = 0.0;
};

void build_serialized_block(EncodedBlockOut& out, BlockType type, uint32_t raw_len,
                            const std::vector<uint8_t>& payload) {
    out.type = type;
    out.raw_len = raw_len;
    out.serialized.reserve(Container::kBlockHeaderBytes + payload.size());
    out.serialized.push_back(static_cast<uint8_t>(type));
    put_u32_le(out.serialized, raw_len);
    put_u32_le(out.serialized, static_cast<uint32_t>(payload.size()));
    out.serialized.insert(out.serialized.end(), payload.begin(), payload.end());
}

EncodedBlockOut encode_block(const uint8_t* orig_data, std::size_t orig_len, Algo algo, bool use_rle,
                             bool compute_counts_and_crc) {
    EncodedBlockOut out;
    if (orig_len == 0) {
        return out;
    }

    out.orig_len = static_cast<uint32_t>(orig_len);
    if (compute_counts_and_crc) {
        out.block_crc = Crc32::compute(orig_data, orig_len);
    }

    std::vector<uint8_t> rle_buf;
    const uint8_t* data = orig_data;
    std::size_t len = orig_len;
    if (use_rle) {
        rle_buf = RleCodec::encode(orig_data, orig_len);
        data = rle_buf.data();
        len = rle_buf.size();
    }

    const uint32_t raw_len = static_cast<uint32_t>(len);

    if (algo == Algo::Stored) {
        if (compute_counts_and_crc) {
            out.counts = Analyzer::analyze(orig_data, orig_len).counts;
        }
        out.serialized.reserve(Container::kBlockHeaderBytes + len);
        out.serialized.push_back(static_cast<uint8_t>(BlockType::Stored));
        put_u32_le(out.serialized, raw_len);
        put_u32_le(out.serialized, raw_len);
        out.serialized.insert(out.serialized.end(), data, data + len);
        out.type = BlockType::Stored;
        out.raw_len = raw_len;
        out.weighted_bits = static_cast<double>(len) * 8.0;
        return out;
    }

    const Frequencies freq = Analyzer::analyze(data, len);
    if (compute_counts_and_crc) {
        out.counts = Analyzer::analyze(orig_data, orig_len).counts;
    }

    // Single distinct symbol (>1 byte) uses SingleSymbol block (1 byte payload).
    if (freq.unique_symbols == 1) {
        if (len > 1) {
            build_serialized_block(out, BlockType::SingleSymbol, raw_len,
                                   std::vector<uint8_t>{data[0]});
            out.weighted_bits = 0.0;
            return out;
        }
        build_serialized_block(out, BlockType::Stored, raw_len,
                               std::vector<uint8_t>(data, data + len));
        out.weighted_bits = 8.0;
        return out;
    }

    // Length-limited Huffman (max 15 bits) helper for Huffman / Adaptive modes.
    auto encode_huffman_path = [&](const uint8_t* buf, std::size_t buf_len, uint32_t buf_raw_len,
                                   const Frequencies& buf_freq) -> EncodedBlockOut {
        EncodedBlockOut res;
        res.orig_len = out.orig_len;
        res.counts = out.counts;
        res.block_crc = out.block_crc;
        if (buf_freq.unique_symbols <= 1) {
            if (buf_len > 1) {
                build_serialized_block(res, BlockType::SingleSymbol, buf_raw_len,
                                       std::vector<uint8_t>{buf[0]});
                res.weighted_bits = 0.0;
                return res;
            }
            build_serialized_block(res, BlockType::Stored, buf_raw_len,
                                   std::vector<uint8_t>(buf, buf + buf_len));
            res.weighted_bits = 8.0;
            return res;
        }
        const CodeLengths lengths = HuffmanBuilder::build_length_limited(buf_freq, 15);
        auto codes_res = CanonicalCoder::build_codes(lengths);
        if (!codes_res.ok()) {
            build_serialized_block(res, BlockType::Stored, buf_raw_len,
                                   std::vector<uint8_t>(buf, buf + buf_len));
            res.weighted_bits = static_cast<double>(buf_len) * 8.0;
            return res;
        }
        const CodeTable& codes = codes_res.value();

        BitWriter writer;
        for (std::size_t i = 0; i < buf_len; ++i) {
            const CanonicalCode& c = codes[buf[i]];
            writer.write_bits(c.code, c.length);
        }
        writer.flush();

        const uint64_t bit_count = writer.bit_count();
        if (bit_count > std::numeric_limits<uint32_t>::max()) {
            build_serialized_block(res, BlockType::Stored, buf_raw_len,
                                   std::vector<uint8_t>(buf, buf + buf_len));
            res.weighted_bits = static_cast<double>(buf_len) * 8.0;
            return res;
        }

        const std::vector<uint8_t>& packed = writer.bytes();
        const bool use_sparse = (buf_freq.unique_symbols <= 63);
        const std::size_t table_bytes = use_sparse ? (1 + 2 * buf_freq.unique_symbols) : 128;
        const std::size_t huff_payload_len = 1 + table_bytes + 4 + packed.size();

        if (huff_payload_len >= buf_len) {
            build_serialized_block(res, BlockType::Stored, buf_raw_len,
                                   std::vector<uint8_t>(buf, buf + buf_len));
            res.weighted_bits = static_cast<double>(buf_len) * 8.0;
            return res;
        }

        std::vector<uint8_t> payload;
        payload.reserve(huff_payload_len);
        payload.push_back(use_sparse ? 1U : 0U);

        if (use_sparse) {
            payload.push_back(static_cast<uint8_t>(buf_freq.unique_symbols - 1));
            for (uint16_t sym = 0; sym < 256; ++sym) {
                if (lengths[sym] > 0) {
                    payload.push_back(static_cast<uint8_t>(sym));
                    payload.push_back(lengths[sym]);
                }
            }
        } else {
            for (std::size_t i = 0; i < 128; ++i) {
                const uint8_t hi = lengths[2 * i];
                const uint8_t lo = lengths[2 * i + 1];
                payload.push_back(static_cast<uint8_t>((hi << 4U) | (lo & 0x0FU)));
            }
        }

        put_u32_le(payload, static_cast<uint32_t>(bit_count));
        payload.insert(payload.end(), packed.begin(), packed.end());
        build_serialized_block(res, BlockType::Huffman, buf_raw_len, payload);
        res.weighted_bits = static_cast<double>(bit_count);
        return res;
    };

    auto encode_lz77h_path = [&](const uint8_t* buf, std::size_t buf_len,
                                 uint32_t buf_raw_len) -> EncodedBlockOut {
        EncodedBlockOut res;
        res.orig_len = out.orig_len;
        res.counts = out.counts;
        res.block_crc = out.block_crc;
        std::vector<uint8_t> payload = Lz77hCodec::encode_block(buf, buf_len);
        if (!payload.empty() && payload.size() < buf_len) {
            build_serialized_block(res, BlockType::Lz77h, buf_raw_len, payload);
            res.weighted_bits = static_cast<double>(payload.size()) * 8.0;
            return res;
        }
        build_serialized_block(res, BlockType::Stored, buf_raw_len,
                               std::vector<uint8_t>(buf, buf + buf_len));
        res.weighted_bits = static_cast<double>(buf_len) * 8.0;
        return res;
    };

    if (algo == Algo::Lz77h) {
        return encode_lz77h_path(data, len, raw_len);
    }

    if (algo == Algo::Adaptive) {
        constexpr std::size_t kSampleCap = 64U * 1024U;
        if (len <= kSampleCap) {
            EncodedBlockOut h_out = encode_huffman_path(data, len, raw_len, freq);
            EncodedBlockOut l_out = encode_lz77h_path(data, len, raw_len);
            if (l_out.serialized.size() < h_out.serialized.size()) {
                return l_out;
            }
            return h_out;
        }
        const Frequencies sample_freq = Analyzer::analyze(data, kSampleCap);
        const EncodedBlockOut h_sample =
            encode_huffman_path(data, kSampleCap, static_cast<uint32_t>(kSampleCap), sample_freq);
        const EncodedBlockOut l_sample =
            encode_lz77h_path(data, kSampleCap, static_cast<uint32_t>(kSampleCap));
        if (l_sample.serialized.size() < h_sample.serialized.size()) {
            return encode_lz77h_path(data, len, raw_len);
        }
        return encode_huffman_path(data, len, raw_len, freq);
    }

    return encode_huffman_path(data, len, raw_len, freq);
}

// Combine two sequential CRC-32 values: crc(A || B) given crc(A), crc(B), len(B).
// Uses standard GF(2) matrix exponentiation on the CRC-32 polynomial 0xEDB88320.
uint32_t gf2_matrix_times(const uint32_t* mat, uint32_t vec) noexcept {
    uint32_t sum = 0;
    while (vec != 0) {
        if ((vec & 1U) != 0U) {
            sum ^= *mat;
        }
        vec >>= 1U;
        ++mat;
    }
    return sum;
}

void gf2_matrix_square(uint32_t* square, const uint32_t* mat) noexcept {
    for (int n = 0; n < 32; ++n) {
        square[n] = gf2_matrix_times(mat, mat[n]);
    }
}

uint32_t crc32_combine(uint32_t crc1, uint32_t crc2, uint64_t len2) noexcept {
    if (len2 == 0) {
        return crc1;
    }
    uint32_t odd[32]{};
    uint32_t even[32]{};

    odd[0] = 0xEDB88320U;
    uint32_t row = 1;
    for (int n = 1; n < 32; ++n) {
        odd[n] = row;
        row <<= 1U;
    }

    gf2_matrix_square(even, odd);
    gf2_matrix_square(odd, even);

    do {
        gf2_matrix_square(even, odd);
        if ((len2 & 1ULL) != 0ULL) {
            crc1 = gf2_matrix_times(even, crc1);
        }
        len2 >>= 1ULL;
        if (len2 == 0) {
            break;
        }
        gf2_matrix_square(odd, even);
        if ((len2 & 1ULL) != 0ULL) {
            crc1 = gf2_matrix_times(odd, crc1);
        }
        len2 >>= 1ULL;
    } while (len2 != 0);

    crc1 ^= crc2;
    return crc1;
}

Result<NzipHeader> parse_and_validate_header(std::istream& in, bool has_known_size,
                                             uint64_t file_size,
                                             const DecompressOptions& options) {
    if (has_known_size && file_size < 4) {
        return Result<NzipHeader>::failure(ErrorCode::Truncated, "File is too small to be .nzip",
                                           "The file appears empty or truncated.");
    }

    uint8_t fixed[Container::kFixedHeaderBytes]{};
    if (!in.read(reinterpret_cast<char*>(fixed), 4)) {
        if (in.eof()) {
            return Result<NzipHeader>::failure(ErrorCode::Truncated,
                                               "Stream is too small to be .nzip");
        }
        return Result<NzipHeader>::failure(ErrorCode::ReadError, "Failed to read file magic");
    }
    if (std::memcmp(fixed, kMagic, 4) != 0) {
        return Result<NzipHeader>::failure(ErrorCode::BadMagic, "Not a NanoZip (.nzip) file",
                                           "Expected NZIP magic header.");
    }

    if (has_known_size && file_size < Container::kMinFileBytes) {
        return Result<NzipHeader>::failure(ErrorCode::Truncated,
                                           "File is smaller than minimum .nzip size");
    }

    if (!in.read(reinterpret_cast<char*>(fixed + 4),
                 static_cast<std::streamsize>(Container::kFixedHeaderBytes - 4))) {
        return Result<NzipHeader>::failure(ErrorCode::Truncated, "Truncated fixed header");
    }

    NzipHeader h;
    h.version = fixed[4];
    h.flags = fixed[5];
    h.algo = fixed[6];
    h.reserved = fixed[7];

    if (h.version > kFormatVersion) {
        return Result<NzipHeader>::failure(
            ErrorCode::UnsupportedVersion,
            "Unsupported .nzip format version " + std::to_string(h.version),
            "Upgrade NanoZip to read newer format versions.");
    }
    if (h.version == 0 || h.reserved != 0 || (h.flags & kFlagReservedMask) != 0) {
        return Result<NzipHeader>::failure(ErrorCode::HeaderCorrupt,
                                           "Invalid header version, reserved byte, or flag bits");
    }

    h.orig_size = get_u64_le(fixed + 8);
    h.block_size = get_u32_le(fixed + 16);
    h.block_count = get_u32_le(fixed + 20);
    h.orig_crc32 = get_u32_le(fixed + 24);

    std::vector<uint8_t> header_bytes(fixed, fixed + Container::kFixedHeaderBytes);

    if ((h.flags & kFlagMetadata) != 0) {
        h.has_metadata = true;
        uint8_t len_buf[2]{};
        if (!in.read(reinterpret_cast<char*>(len_buf), 2)) {
            return Result<NzipHeader>::failure(ErrorCode::Truncated,
                                               "Truncated metadata length");
        }
        const uint16_t name_len = get_u16_le(len_buf);
        if (name_len > kMaxMetadataNameLen) {
            return Result<NzipHeader>::failure(ErrorCode::HeaderCorrupt,
                                               "Metadata filename length exceeds 1024 bytes");
        }
        header_bytes.insert(header_bytes.end(), len_buf, len_buf + 2);

        if (has_known_size &&
            Container::kFixedHeaderBytes + 2 + name_len + 8 + Container::kHeaderCrcBytes +
                    Container::kFooterBytes >
                file_size) {
            return Result<NzipHeader>::failure(ErrorCode::Truncated,
                                               "File truncated inside metadata");
        }

        h.filename.resize(name_len);
        if (name_len > 0 && !in.read(&h.filename[0], static_cast<std::streamsize>(name_len))) {
            return Result<NzipHeader>::failure(ErrorCode::Truncated,
                                               "Truncated metadata filename");
        }
        header_bytes.insert(header_bytes.end(), h.filename.begin(), h.filename.end());

        uint8_t mtime_buf[8]{};
        if (!in.read(reinterpret_cast<char*>(mtime_buf), 8)) {
            return Result<NzipHeader>::failure(ErrorCode::Truncated, "Truncated metadata mtime");
        }
        h.mtime = static_cast<int64_t>(get_u64_le(mtime_buf));
        header_bytes.insert(header_bytes.end(), mtime_buf, mtime_buf + 8);
    }

    uint8_t hcrc_buf[4]{};
    if (!in.read(reinterpret_cast<char*>(hcrc_buf), 4)) {
        return Result<NzipHeader>::failure(ErrorCode::Truncated, "Truncated header CRC-32");
    }
    h.header_crc32 = get_u32_le(hcrc_buf);

    const uint32_t computed_hcrc = Crc32::compute(header_bytes);
    if (computed_hcrc != h.header_crc32) {
        return Result<NzipHeader>::failure(ErrorCode::HeaderCorrupt, "Header CRC-32 mismatch",
                                           "The .nzip header is corrupted.");
    }

    if (h.has_metadata) {
        for (unsigned char c : h.filename) {
            if (c == '/' || c == '\\' || c == '\0') {
                return Result<NzipHeader>::failure(ErrorCode::HeaderCorrupt,
                                                   "Metadata filename contains invalid characters");
            }
        }
    }

    if (h.algo > static_cast<uint8_t>(Algo::Adaptive)) {
        return Result<NzipHeader>::failure(ErrorCode::HeaderCorrupt, "Unknown algorithm id");
    }

    const bool encrypted = (h.flags & kFlagEncrypted) != 0;
    const uint64_t enc_header_bytes = encrypted ? EncryptionHeader::kSerializedBytes : 0ULL;

    if (h.orig_size > options.max_output_bytes) {
        return Result<NzipHeader>::failure(
            ErrorCode::SizeLimit,
            "Declared original size exceeds safety limit (" +
                std::to_string(options.max_output_bytes) + " bytes)",
            "Raise the size limit if this file is legitimate.");
    }

    if (h.orig_size == 0) {
        if (h.block_count != 0) {
            return Result<NzipHeader>::failure(ErrorCode::HeaderCorrupt,
                                               "Empty file must have zero blocks");
        }
        if (has_known_size) {
            const uint64_t consumed = header_bytes.size() + Container::kHeaderCrcBytes;
            const uint64_t min_tail =
                enc_header_bytes + (encrypted ? (4ULL + CryptoStreamWriter::kAuthTagBytes) : 0ULL) +
                Container::kFooterBytes;
            if (file_size < consumed + min_tail) {
                return Result<NzipHeader>::failure(ErrorCode::Truncated,
                                                   "Empty file truncated before footer");
            }
        }
    } else {
        if (h.block_size == 0) {
            return Result<NzipHeader>::failure(ErrorCode::HeaderCorrupt,
                                               "Block size must be positive for non-empty data");
        }
        if (h.block_size > options.max_block_bytes) {
            return Result<NzipHeader>::failure(ErrorCode::SizeLimit,
                                               "Declared block size exceeds safety limit");
        }
        const uint64_t expected_blocks = ((h.orig_size - 1ULL) / h.block_size) + 1ULL;
        if ((h.flags & kFlagRle) == 0) {
            if (h.block_count != expected_blocks) {
                return Result<NzipHeader>::failure(
                    ErrorCode::HeaderCorrupt, "Block count inconsistent with original and block sizes");
            }
        } else {
            if (h.block_count == 0 || h.block_count > expected_blocks + 1ULL) {
                return Result<NzipHeader>::failure(
                    ErrorCode::HeaderCorrupt, "RLE block count inconsistent with original size");
            }
        }
        if (has_known_size) {
            const uint64_t consumed = header_bytes.size() + Container::kHeaderCrcBytes;
            const uint64_t remaining = (file_size > consumed) ? (file_size - consumed) : 0ULL;
            const uint64_t min_per_block =
                encrypted ? (4ULL + Container::kBlockHeaderBytes + CryptoStreamWriter::kAuthTagBytes)
                          : Container::kBlockHeaderBytes;
            if (remaining < enc_header_bytes + Container::kFooterBytes ||
                static_cast<uint64_t>(h.block_count) * min_per_block >
                    remaining - enc_header_bytes - Container::kFooterBytes) {
                return Result<NzipHeader>::failure(ErrorCode::Truncated,
                                                   "File truncated before declared block headers");
            }
        }
    }

    return Result<NzipHeader>::success(std::move(h));
}

struct DecodedBlockOut {
    std::vector<uint8_t> data;
    uint32_t crc = 0;
};

Result<DecodedBlockOut> decode_block_payload(uint8_t block_type, uint32_t raw_len,
                                             const std::vector<uint8_t>& payload, bool use_rle,
                                             uint64_t max_rle_out) {
    auto finalize_block = [use_rle, max_rle_out](std::vector<uint8_t>&& raw_bytes)
        -> Result<DecodedBlockOut> {
        DecodedBlockOut out;
        if (use_rle) {
            auto rle_res = RleCodec::decode(raw_bytes, max_rle_out);
            if (!rle_res.ok()) {
                return Result<DecodedBlockOut>::failure(rle_res.error());
            }
            out.data = std::move(rle_res.value());
        } else {
            out.data = std::move(raw_bytes);
        }
        out.crc = Crc32::compute(out.data);
        return Result<DecodedBlockOut>::success(std::move(out));
    };

    if (block_type == static_cast<uint8_t>(BlockType::Stored)) {
        if (payload.size() != raw_len) {
            return Result<DecodedBlockOut>::failure(ErrorCode::DataCorrupt,
                                                    "Stored block length mismatch");
        }
        return finalize_block(std::vector<uint8_t>(payload));
    }

    if (block_type == static_cast<uint8_t>(BlockType::SingleSymbol)) {
        if (payload.size() != 1 || raw_len == 0) {
            return Result<DecodedBlockOut>::failure(ErrorCode::DataCorrupt,
                                                    "Invalid single-symbol block");
        }
        return finalize_block(std::vector<uint8_t>(raw_len, payload[0]));
    }

    if (block_type == static_cast<uint8_t>(BlockType::Huffman)) {
        if (payload.size() < 1 + 4) {
            return Result<DecodedBlockOut>::failure(ErrorCode::DataCorrupt,
                                                    "Truncated Huffman block header");
        }
        const uint8_t table_mode = payload[0];
        std::size_t pos = 1;
        CodeLengths lengths{};

        if (table_mode == 0) {
            if (payload.size() < pos + 128 + 4) {
                return Result<DecodedBlockOut>::failure(ErrorCode::DataCorrupt,
                                                        "Truncated dense Huffman table");
            }
            for (std::size_t i = 0; i < 128; ++i) {
                const uint8_t b = payload[pos + i];
                lengths[2 * i] = static_cast<uint8_t>((b >> 4U) & 0x0FU);
                lengths[2 * i + 1] = static_cast<uint8_t>(b & 0x0FU);
            }
            pos += 128;
        } else if (table_mode == 1) {
            if (payload.size() < pos + 1) {
                return Result<DecodedBlockOut>::failure(ErrorCode::DataCorrupt,
                                                        "Truncated sparse Huffman count");
            }
            const uint16_t count = static_cast<uint16_t>(payload[pos++]) + 1U;
            if (count < 2 || payload.size() < pos + static_cast<std::size_t>(count) * 2 + 4) {
                return Result<DecodedBlockOut>::failure(ErrorCode::DataCorrupt,
                                                        "Invalid sparse Huffman table");
            }
            std::array<bool, 256> seen{};
            for (uint16_t i = 0; i < count; ++i) {
                const uint8_t sym = payload[pos++];
                const uint8_t len = payload[pos++];
                if (len == 0 || len > 15 || seen[sym]) {
                    return Result<DecodedBlockOut>::failure(
                        ErrorCode::DataCorrupt, "Invalid or duplicate entry in sparse table");
                }
                seen[sym] = true;
                lengths[sym] = len;
            }
        } else {
            return Result<DecodedBlockOut>::failure(ErrorCode::DataCorrupt,
                                                    "Unknown Huffman table mode");
        }

        uint16_t non_zero = 0;
        for (uint8_t len : lengths) {
            if (len > 15) {
                return Result<DecodedBlockOut>::failure(ErrorCode::DataCorrupt,
                                                        "Code length exceeds 15 bits");
            }
            if (len > 0) {
                ++non_zero;
            }
        }
        if (non_zero < 2) {
            return Result<DecodedBlockOut>::failure(ErrorCode::DataCorrupt,
                                                    "Huffman block must have at least 2 symbols");
        }

        const uint32_t bit_count = get_u32_le(payload.data() + pos);
        pos += 4;
        const std::size_t packed_bytes = (static_cast<std::size_t>(bit_count) + 7U) / 8U;
        if (pos + packed_bytes != payload.size()) {
            return Result<DecodedBlockOut>::failure(
                ErrorCode::DataCorrupt, "Huffman block payload length mismatches bit count");
        }

        auto dt_res = DecodeTable::build(lengths);
        if (!dt_res.ok()) {
            return Result<DecodedBlockOut>::failure(dt_res.error());
        }

        BitReader reader(payload.data() + pos, packed_bytes, bit_count);
        auto decoded = dt_res.value().decode(reader, raw_len);
        if (!decoded.ok()) {
            return Result<DecodedBlockOut>::failure(decoded.error());
        }

        return finalize_block(std::move(decoded.value()));
    }

    if (block_type == static_cast<uint8_t>(BlockType::Lz77h)) {
        auto decoded = Lz77hCodec::decode_block(payload.data(), payload.size(), raw_len);
        if (!decoded.ok()) {
            return Result<DecodedBlockOut>::failure(decoded.error());
        }
        return finalize_block(std::move(decoded.value()));
    }

    return Result<DecodedBlockOut>::failure(ErrorCode::DataCorrupt, "Unknown block type");
}

Result<Stats> decode_stream(std::istream& in, bool has_known_size, uint64_t file_size,
                            std::ostream* out_stream, std::vector<uint8_t>* out_vec,
                            const DecompressOptions& options) {
    const auto t0 = std::chrono::steady_clock::now();

    report_progress(options.on_progress, 0.0, Stage::Verifying);
    auto hdr_res = parse_and_validate_header(in, has_known_size, file_size, options);
    if (!hdr_res.ok()) {
        return Result<Stats>::failure(hdr_res.error());
    }
    const NzipHeader& h = hdr_res.value();
    const bool encrypted = (h.flags & kFlagEncrypted) != 0;

    uint64_t compressed_bytes_read = 0;  // tracks payload bytes when !has_known_size
    if (has_known_size) {
        const std::streamoff pos = in.tellg();
        if (pos >= 0) {
            compressed_bytes_read = static_cast<uint64_t>(pos);
        }
    }

    CryptoStreamReader enc_reader;
    if (encrypted) {
        std::array<uint8_t, EncryptionHeader::kSerializedBytes> enc_hdr_buf{};
        if (!in.read(reinterpret_cast<char*>(enc_hdr_buf.data()), enc_hdr_buf.size())) {
            return Result<Stats>::failure(ErrorCode::Truncated, "Truncated encryption header");
        }
        compressed_bytes_read += EncryptionHeader::kSerializedBytes;

        auto enc_hdr_res = EncryptionHeader::deserialize(enc_hdr_buf.data(), enc_hdr_buf.size());
        if (!enc_hdr_res.ok()) {
            return Result<Stats>::failure(enc_hdr_res.error());
        }
        auto init_res = enc_reader.init(options.password, enc_hdr_res.value());
        if (!init_res.ok()) {
            return Result<Stats>::failure(init_res.error());
        }

        if (h.block_count == 0) {
            uint8_t len_buf[4]{};
            if (!in.read(reinterpret_cast<char*>(len_buf), 4)) {
                return Result<Stats>::failure(ErrorCode::Truncated,
                                              "Truncated encrypted empty chunk");
            }
            const uint32_t chunk_len = get_u32_le(len_buf);
            if (chunk_len > 4096U) {
                return Result<Stats>::failure(ErrorCode::SizeLimit,
                                              "Encrypted empty chunk exceeds safety limit");
            }
            if (has_known_size) {
                const std::streamoff cur_pos = in.tellg();
                if (cur_pos < 0 ||
                    static_cast<uint64_t>(cur_pos) + chunk_len + Container::kFooterBytes >
                        file_size) {
                    return Result<Stats>::failure(ErrorCode::Truncated,
                                                  "File truncated inside encrypted empty chunk");
                }
            }
            std::vector<uint8_t> cipher_buf(chunk_len);
            if (chunk_len > 0 &&
                !in.read(reinterpret_cast<char*>(cipher_buf.data()), chunk_len)) {
                return Result<Stats>::failure(ErrorCode::Truncated,
                                              "Failed reading encrypted empty chunk");
            }
            auto open_res = enc_reader.open_chunk(cipher_buf, true);
            if (!open_res.ok()) {
                return Result<Stats>::failure(open_res.error());
            }
            if (!open_res.value().empty()) {
                return Result<Stats>::failure(ErrorCode::DataCorrupt,
                                              "Encrypted empty chunk is non-empty");
            }
            compressed_bytes_read += 4ULL + chunk_len;
        }
    }

    const uint32_t threads = resolve_threads(options.threads);
    const std::size_t max_in_flight =
        (threads <= 1 || h.block_count <= 1) ? 1 : static_cast<std::size_t>(threads) * 2U;

    std::unique_ptr<ThreadPool> pool;
    if (max_in_flight > 1) {
        pool = std::make_unique<ThreadPool>(threads);
    }

    uint64_t total_scheduled = 0;
    uint64_t total_decoded = 0;
    uint32_t running_crc = Crc32::kInitial;
    std::deque<std::future<Result<DecodedBlockOut>>> in_flight;

    auto consume_one = [&]() -> Result<void> {
        auto res = in_flight.front().get();
        in_flight.pop_front();
        if (!res.ok()) {
            return Result<void>::failure(res.error());
        }
        const DecodedBlockOut& blk = res.value();
        running_crc = crc32_combine(running_crc, blk.crc, blk.data.size());
        total_decoded += blk.data.size();

        if (out_vec != nullptr) {
            out_vec->insert(out_vec->end(), blk.data.begin(), blk.data.end());
        }
        if (out_stream != nullptr && !blk.data.empty()) {
            out_stream->write(reinterpret_cast<const char*>(blk.data.data()),
                              static_cast<std::streamsize>(blk.data.size()));
            if (!out_stream->good()) {
                return Result<void>::failure(ErrorCode::WriteError,
                                             "Failed writing decompressed output");
            }
        }
        return Result<void>::success();
    };

    auto drain_in_flight = [&in_flight]() {
        while (!in_flight.empty()) {
            in_flight.front().wait();
            in_flight.pop_front();
        }
    };

    for (uint32_t b = 0; b < h.block_count; ++b) {
        if (is_cancelled(options.cancel)) {
            drain_in_flight();
            return Result<Stats>::failure(ErrorCode::Cancelled, "Operation cancelled");
        }

        uint8_t btype = 0;
        uint32_t raw_len = 0;
        uint32_t payload_len = 0;
        std::vector<uint8_t> payload_buf;

        const bool use_rle = (h.flags & kFlagRle) != 0;
        const uint64_t rle_raw_limit =
            static_cast<uint64_t>(h.block_size) + (static_cast<uint64_t>(h.block_size) / 128ULL) + 16ULL;

        auto validate_block_dims = [&](uint32_t rl, uint32_t pl) -> Result<void> {
            if (rl == 0 || rl > options.max_block_bytes ||
                (!use_rle && (rl > h.block_size || rl > h.orig_size - total_scheduled)) ||
                (use_rle && rl > rle_raw_limit)) {
                return Result<void>::failure(ErrorCode::DataCorrupt, "Invalid block raw_len");
            }
            if (pl > options.max_block_bytes + 512U) {
                return Result<void>::failure(ErrorCode::SizeLimit,
                                             "Block payload exceeds safety limit");
            }
            return Result<void>::success();
        };

        if (encrypted) {
            uint8_t len_buf[4]{};
            if (!in.read(reinterpret_cast<char*>(len_buf), 4)) {
                drain_in_flight();
                return Result<Stats>::failure(ErrorCode::Truncated,
                                              "Truncated encrypted chunk length");
            }
            const uint32_t chunk_len = get_u32_le(len_buf);
            if (chunk_len > options.max_block_bytes + 4096U) {
                drain_in_flight();
                return Result<Stats>::failure(ErrorCode::SizeLimit,
                                              "Encrypted chunk exceeds safety limit");
            }
            if (has_known_size) {
                const std::streamoff cur_pos = in.tellg();
                if (cur_pos < 0 ||
                    static_cast<uint64_t>(cur_pos) + chunk_len + Container::kFooterBytes >
                        file_size) {
                    drain_in_flight();
                    return Result<Stats>::failure(ErrorCode::Truncated,
                                                  "File truncated inside encrypted block");
                }
            }
            std::vector<uint8_t> cipher_buf(chunk_len);
            if (chunk_len > 0 &&
                !in.read(reinterpret_cast<char*>(cipher_buf.data()), chunk_len)) {
                drain_in_flight();
                return Result<Stats>::failure(ErrorCode::Truncated,
                                              "Failed reading encrypted block");
            }
            const bool is_final = (b + 1 == h.block_count);
            auto plain_res = enc_reader.open_chunk(cipher_buf, is_final);
            if (!plain_res.ok()) {
                drain_in_flight();
                return Result<Stats>::failure(plain_res.error());
            }
            const std::vector<uint8_t>& plain_blk = plain_res.value();
            if (plain_blk.size() < Container::kBlockHeaderBytes) {
                drain_in_flight();
                return Result<Stats>::failure(ErrorCode::DataCorrupt,
                                              "Decrypted block shorter than block header");
            }
            btype = plain_blk[0];
            raw_len = get_u32_le(plain_blk.data() + 1);
            payload_len = get_u32_le(plain_blk.data() + 5);
            if (Container::kBlockHeaderBytes + static_cast<uint64_t>(payload_len) !=
                plain_blk.size()) {
                drain_in_flight();
                return Result<Stats>::failure(ErrorCode::DataCorrupt,
                                              "Decrypted block payload length mismatch");
            }
            auto dim_res = validate_block_dims(raw_len, payload_len);
            if (!dim_res.ok()) {
                drain_in_flight();
                return Result<Stats>::failure(dim_res.error());
            }
            payload_buf.assign(plain_blk.begin() + Container::kBlockHeaderBytes, plain_blk.end());
            compressed_bytes_read += 4ULL + chunk_len;
        } else {
            uint8_t bh[Container::kBlockHeaderBytes]{};
            if (!in.read(reinterpret_cast<char*>(bh), Container::kBlockHeaderBytes)) {
                drain_in_flight();
                return Result<Stats>::failure(ErrorCode::Truncated, "Truncated block header");
            }
            btype = bh[0];
            raw_len = get_u32_le(bh + 1);
            payload_len = get_u32_le(bh + 5);

            auto dim_res = validate_block_dims(raw_len, payload_len);
            if (!dim_res.ok()) {
                drain_in_flight();
                return Result<Stats>::failure(dim_res.error());
            }

            if (has_known_size) {
                const std::streamoff cur_pos = in.tellg();
                if (cur_pos < 0 ||
                    static_cast<uint64_t>(cur_pos) + payload_len + Container::kFooterBytes >
                        file_size) {
                    drain_in_flight();
                    return Result<Stats>::failure(ErrorCode::Truncated,
                                                  "File truncated inside block");
                }
            }

            payload_buf.resize(payload_len);
            if (payload_len > 0 &&
                !in.read(reinterpret_cast<char*>(payload_buf.data()), payload_len)) {
                drain_in_flight();
                return Result<Stats>::failure(ErrorCode::Truncated,
                                              "Failed reading block payload");
            }
            compressed_bytes_read += Container::kBlockHeaderBytes + payload_len;
        }

        total_scheduled += raw_len;

        if (pool) {
            const uint64_t max_rle_out = h.block_size;
            in_flight.push_back(pool->submit(
                [btype, raw_len, use_rle, max_rle_out, p = std::move(payload_buf)]() mutable {
                    return decode_block_payload(btype, raw_len, p, use_rle, max_rle_out);
                }));
            if (in_flight.size() >= max_in_flight) {
                auto c_res = consume_one();
                if (!c_res.ok()) {
                    while (!in_flight.empty()) {
                        in_flight.front().wait();
                        in_flight.pop_front();
                    }
                    return Result<Stats>::failure(c_res.error());
                }
            }
        } else {
            auto blk_res =
                decode_block_payload(btype, raw_len, payload_buf, use_rle, h.block_size);
            if (!blk_res.ok()) {
                return Result<Stats>::failure(blk_res.error());
            }
            const DecodedBlockOut& blk = blk_res.value();
            running_crc = crc32_combine(running_crc, blk.crc, blk.data.size());
            total_decoded += blk.data.size();
            if (out_vec != nullptr) {
                out_vec->insert(out_vec->end(), blk.data.begin(), blk.data.end());
            }
            if (out_stream != nullptr && !blk.data.empty()) {
                out_stream->write(reinterpret_cast<const char*>(blk.data.data()),
                                  static_cast<std::streamsize>(blk.data.size()));
                if (!out_stream->good()) {
                    return Result<Stats>::failure(ErrorCode::WriteError,
                                                 "Failed writing decompressed output");
                }
            }
        }

        if (h.block_count > 0) {
            report_progress(options.on_progress,
                            (static_cast<double>(b + 1) / static_cast<double>(h.block_count)) *
                                95.0,
                            Stage::Writing);
        }
    }

    while (!in_flight.empty()) {
        auto c_res = consume_one();
        if (!c_res.ok()) {
            while (!in_flight.empty()) {
                in_flight.front().wait();
                in_flight.pop_front();
            }
            return Result<Stats>::failure(c_res.error());
        }
    }

    if (total_decoded != h.orig_size) {
        return Result<Stats>::failure(ErrorCode::DataCorrupt,
                                      "Decoded byte count does not match header orig_size");
    }

    report_progress(options.on_progress, 98.0, Stage::Verifying);

    uint8_t footer[Container::kFooterBytes]{};
    if (!in.read(reinterpret_cast<char*>(footer), Container::kFooterBytes) ||
        std::memcmp(footer, kFooter, Container::kFooterBytes) != 0) {
        return Result<Stats>::failure(ErrorCode::Truncated, "Missing or invalid NZED footer");
    }
    compressed_bytes_read += Container::kFooterBytes;

    if (running_crc != h.orig_crc32) {
        return Result<Stats>::failure(ErrorCode::DataCorrupt, "Payload CRC-32 mismatch",
                                      "The compressed data is corrupted.");
    }

    report_progress(options.on_progress, 100.0, Stage::Verifying);

    const auto t1 = std::chrono::steady_clock::now();
    Stats stats;
    stats.original_size = h.orig_size;
    stats.compressed_size = has_known_size ? file_size : compressed_bytes_read;
    stats.algo = h.algo;
    stats.block_size = h.block_size;
    stats.block_count = h.block_count;
    stats.orig_crc32 = h.orig_crc32;
    stats.stored_fallback = ((h.flags & kFlagAllStored) != 0) || (h.algo == 0);
    stats.encrypted = (h.flags & kFlagEncrypted) != 0;
    stats.rle = (h.flags & kFlagRle) != 0;
    stats.has_metadata = h.has_metadata;
    stats.filename = h.filename;
    stats.mtime = h.mtime;
    stats.duration_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    stats.finalize_derived();
    return Result<Stats>::success(std::move(stats));
}

fs::path make_temp_path_for(const fs::path& target) {
    static std::atomic<uint64_t> counter{0};
    const uint64_t id = ++counter;
    const auto now_ns = std::chrono::steady_clock::now().time_since_epoch().count();
    return target.string() + ".nanozip.tmp." + std::to_string(now_ns) + "." + std::to_string(id);
}

Result<Stats> compress_stream_to_file(std::istream& in, uint64_t known_input_size,
                                      bool has_known_input_size, const fs::path& staging_file,
                                      const CompressOptions& options) {
    const auto t0 = std::chrono::steady_clock::now();
    const uint32_t block_size = (options.block_size == 0) ? kDefaultBlockSize : options.block_size;
    const uint32_t threads = resolve_threads(options.threads);
    const std::size_t max_in_flight =
        (threads <= 1) ? 1 : static_cast<std::size_t>(threads) * 2U;

    const bool encrypted = !options.password.empty();

    NzipHeader header;
    header.version = kFormatVersion;
    header.algo = static_cast<uint8_t>(options.algo);
    if (encrypted) {
        header.flags |= kFlagEncrypted;
    }
    if (options.rle) {
        header.flags |= kFlagRle;
    }
    header.block_size = block_size;
    if (options.include_metadata) {
        header.flags |= kFlagMetadata;
        header.has_metadata = true;
        header.filename = Container::sanitize_filename(options.filename);
        header.mtime = options.mtime;
    }

    const std::vector<uint8_t> placeholder = serialize_header_with_crc(header);

    auto cleanup_tmp = [&staging_file]() {
        std::error_code rm_ec;
        fs::remove(staging_file, rm_ec);
    };

    std::fstream out(staging_file,
                     std::ios::binary | std::ios::in | std::ios::out | std::ios::trunc);
    if (!out.is_open()) {
        return Result<Stats>::failure(ErrorCode::WriteError,
                                     "Cannot create temporary output file");
    }

    out.write(reinterpret_cast<const char*>(placeholder.data()),
              static_cast<std::streamsize>(placeholder.size()));
    if (!out.good()) {
        cleanup_tmp();
        return Result<Stats>::failure(ErrorCode::WriteError, "Failed writing output header");
    }

    CryptoStreamWriter enc_writer;
    if (encrypted) {
        auto enc_init = enc_writer.init(options.password, options.kdf_preset);
        if (!enc_init.ok()) {
            out.close();
            cleanup_tmp();
            return Result<Stats>::failure(enc_init.error());
        }
        const std::vector<uint8_t> enc_hdr_bytes = enc_init.value().serialize();
        out.write(reinterpret_cast<const char*>(enc_hdr_bytes.data()),
                  static_cast<std::streamsize>(enc_hdr_bytes.size()));
        if (!out.good()) {
            out.close();
            cleanup_tmp();
            return Result<Stats>::failure(ErrorCode::WriteError,
                                          "Failed writing encryption header");
        }
    }

    std::unique_ptr<ThreadPool> pool;
    if (max_in_flight > 1) {
        pool = std::make_unique<ThreadPool>(threads);
    }

    std::array<uint64_t, 256> total_counts{};
    uint64_t total_orig = 0;
    uint32_t block_count = 0;
    uint32_t orig_crc = Crc32::kInitial;
    bool all_stored = true;
    double total_coded_bits = 0.0;

    std::deque<std::future<EncodedBlockOut>> in_flight;
    std::optional<std::vector<uint8_t>> pending_plain_chunk;

    auto write_encrypted_chunk = [&](const std::vector<uint8_t>& plain,
                                     bool is_final) -> Result<void> {
        auto sealed_res = enc_writer.seal_chunk(plain, is_final);
        if (!sealed_res.ok()) {
            return Result<void>::failure(sealed_res.error());
        }
        const std::vector<uint8_t>& sealed = sealed_res.value();
        std::vector<uint8_t> len_bytes;
        len_bytes.reserve(4);
        put_u32_le(len_bytes, static_cast<uint32_t>(sealed.size()));
        out.write(reinterpret_cast<const char*>(len_bytes.data()), 4);
        if (!sealed.empty()) {
            out.write(reinterpret_cast<const char*>(sealed.data()),
                      static_cast<std::streamsize>(sealed.size()));
        }
        if (!out.good()) {
            return Result<void>::failure(ErrorCode::WriteError,
                                         "Failed writing encrypted block");
        }
        return Result<void>::success();
    };

    auto write_completed_block = [&](const EncodedBlockOut& blk) -> Result<void> {
        if (blk.type != BlockType::Stored) {
            all_stored = false;
        }
        total_coded_bits += blk.weighted_bits;
        orig_crc = crc32_combine(orig_crc, blk.block_crc, blk.orig_len);
        for (std::size_t s = 0; s < 256; ++s) {
            total_counts[s] += blk.counts[s];
        }

        if (encrypted) {
            if (pending_plain_chunk.has_value()) {
                auto enc_res = write_encrypted_chunk(*pending_plain_chunk, false);
                if (!enc_res.ok()) {
                    return enc_res;
                }
            }
            pending_plain_chunk = blk.serialized;
            return Result<void>::success();
        }

        out.write(reinterpret_cast<const char*>(blk.serialized.data()),
                  static_cast<std::streamsize>(blk.serialized.size()));
        if (!out.good()) {
            return Result<void>::failure(ErrorCode::WriteError, "Failed writing compressed block");
        }
        return Result<void>::success();
    };

    report_progress(options.on_progress, 0.0, Stage::Analyzing);

    while (in.good()) {
        if (is_cancelled(options.cancel)) {
            while (!in_flight.empty()) {
                in_flight.front().wait();
                in_flight.pop_front();
            }
            out.close();
            cleanup_tmp();
            return Result<Stats>::failure(ErrorCode::Cancelled, "Operation cancelled");
        }

        const std::size_t read_cap =
            (has_known_input_size && known_input_size > total_orig)
                ? static_cast<std::size_t>(
                      std::min<uint64_t>(block_size, known_input_size - total_orig))
                : static_cast<std::size_t>(block_size);
        std::vector<uint8_t> block_buf(read_cap);
        in.read(reinterpret_cast<char*>(block_buf.data()), static_cast<std::streamsize>(read_cap));
        const std::streamsize got = in.gcount();
        if (got <= 0) {
            break;
        }
        const auto ugot = static_cast<std::size_t>(got);
        block_buf.resize(ugot);
        total_orig += ugot;
        ++block_count;

        if (pool) {
            const Algo algo = options.algo;
            const bool use_rle = options.rle;
            in_flight.push_back(pool->submit([buf = std::move(block_buf), algo, use_rle]() {
                return encode_block(buf.data(), buf.size(), algo, use_rle, true);
            }));

            if (in_flight.size() >= max_in_flight) {
                const EncodedBlockOut blk = in_flight.front().get();
                in_flight.pop_front();
                auto w_res = write_completed_block(blk);
                if (!w_res.ok()) {
                    while (!in_flight.empty()) {
                        in_flight.front().wait();
                        in_flight.pop_front();
                    }
                    out.close();
                    cleanup_tmp();
                    return Result<Stats>::failure(w_res.error());
                }
            }
        } else {
            const EncodedBlockOut blk =
                encode_block(block_buf.data(), ugot, options.algo, options.rle, true);
            auto w_res = write_completed_block(blk);
            if (!w_res.ok()) {
                out.close();
                cleanup_tmp();
                return Result<Stats>::failure(w_res.error());
            }
        }

        if (has_known_input_size && known_input_size > 0) {
            report_progress(
                options.on_progress,
                (static_cast<double>(total_orig) / static_cast<double>(known_input_size)) * 95.0,
                Stage::Encoding);
        }
    }

    if (in.bad()) {
        while (!in_flight.empty()) {
            in_flight.front().wait();
            in_flight.pop_front();
        }
        out.close();
        cleanup_tmp();
        return Result<Stats>::failure(ErrorCode::ReadError, "Failed while reading input stream");
    }

    while (!in_flight.empty()) {
        if (is_cancelled(options.cancel)) {
            while (!in_flight.empty()) {
                in_flight.front().wait();
                in_flight.pop_front();
            }
            out.close();
            cleanup_tmp();
            return Result<Stats>::failure(ErrorCode::Cancelled, "Operation cancelled");
        }
        const EncodedBlockOut blk = in_flight.front().get();
        in_flight.pop_front();
        auto w_res = write_completed_block(blk);
        if (!w_res.ok()) {
            while (!in_flight.empty()) {
                in_flight.front().wait();
                in_flight.pop_front();
            }
            out.close();
            cleanup_tmp();
            return Result<Stats>::failure(w_res.error());
        }
    }

    if (encrypted) {
        Result<void> final_enc = Result<void>::success();
        if (pending_plain_chunk.has_value()) {
            final_enc = write_encrypted_chunk(*pending_plain_chunk, true);
            pending_plain_chunk.reset();
        } else {
            final_enc = write_encrypted_chunk(std::vector<uint8_t>{}, true);
        }
        if (!final_enc.ok()) {
            out.close();
            cleanup_tmp();
            return Result<Stats>::failure(final_enc.error());
        }
    }

    report_progress(options.on_progress, 98.0, Stage::Writing);

    out.write(reinterpret_cast<const char*>(kFooter), Container::kFooterBytes);
    if (!out.good()) {
        out.close();
        cleanup_tmp();
        return Result<Stats>::failure(ErrorCode::WriteError, "Failed writing footer");
    }

    header.orig_size = total_orig;
    header.block_count = block_count;
    header.orig_crc32 = orig_crc;
    if (block_count > 0 && all_stored) {
        header.flags |= kFlagAllStored;
    }

    const std::vector<uint8_t> final_header = serialize_header_with_crc(header);
    out.seekp(0, std::ios::beg);
    out.write(reinterpret_cast<const char*>(final_header.data()),
              static_cast<std::streamsize>(final_header.size()));
    out.flush();
    if (!out.good()) {
        out.close();
        cleanup_tmp();
        return Result<Stats>::failure(ErrorCode::WriteError, "Failed finalizing header");
    }

    out.seekg(0, std::ios::end);
    const std::streamoff comp_size = out.tellg();
    out.close();

    report_progress(options.on_progress, 100.0, Stage::Writing);

    const auto t1 = std::chrono::steady_clock::now();
    Stats stats;
    stats.original_size = total_orig;
    stats.compressed_size = static_cast<uint64_t>(comp_size);
    stats.entropy = Analyzer::compute_entropy(total_counts, total_orig);
    stats.avg_code_length =
        (total_orig > 0) ? (total_coded_bits / static_cast<double>(total_orig)) : 0.0;
    stats.algo = header.algo;
    stats.block_size = block_size;
    stats.block_count = block_count;
    stats.orig_crc32 = orig_crc;
    stats.stored_fallback = (block_count > 0 && all_stored) || (options.algo == Algo::Stored);
    stats.encrypted = encrypted;
    stats.rle = options.rle;
    stats.has_metadata = header.has_metadata;
    stats.filename = header.filename;
    stats.mtime = header.mtime;
    stats.duration_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    stats.finalize_derived();
    return Result<Stats>::success(std::move(stats));
}

}  // namespace

std::string Container::sanitize_filename(const std::string& raw_name) {
    std::string base = raw_name;
    const std::size_t slash = base.find_last_of("/\\");
    if (slash != std::string::npos) {
        base = base.substr(slash + 1);
    }
    std::string clean;
    clean.reserve(std::min<std::size_t>(base.size(), kMaxMetadataNameLen));
    for (unsigned char c : base) {
        if (c < 0x20 || c == 0x7F || c == '/' || c == '\\') {
            continue;
        }
        clean.push_back(static_cast<char>(c));
        if (clean.size() >= kMaxMetadataNameLen) {
            break;
        }
    }
    return clean;
}

Result<Stats> Container::compress_file(const std::string& input_path,
                                       const std::string& output_path,
                                       const CompressOptions& options) {
    const bool from_stdin = (input_path == "-");
    const bool to_stdout = (output_path == "-");

    std::ifstream file_in;
    uint64_t known_size = 0;
    bool has_known_size = false;

    if (!from_stdin) {
        std::error_code ec;
        if (!fs::exists(input_path, ec)) {
            return Result<Stats>::failure(ErrorCode::FileNotFound,
                                         "Input file does not exist: " + input_path);
        }
        if (fs::is_directory(input_path, ec)) {
            return Result<Stats>::failure(
                ErrorCode::UnsupportedType, "Input path is a directory: " + input_path,
                "Directory compression requires an archive (Phase 6).");
        }
        known_size = fs::file_size(input_path, ec);
        if (!ec) {
            has_known_size = true;
        }
        file_in.open(input_path, std::ios::binary);
        if (!file_in.is_open()) {
            return Result<Stats>::failure(ErrorCode::ReadError,
                                         "Cannot open input file: " + input_path);
        }
    }

    CompressOptions effective = options;
    if (effective.include_metadata && !from_stdin) {
        if (effective.filename.empty()) {
            effective.filename = input_path;
        }
        if (effective.mtime == 0) {
            struct stat st{};
            if (::lstat(input_path.c_str(), &st) == 0 && st.st_mtime >= 0) {
                effective.mtime = static_cast<int64_t>(st.st_mtime);
            }
        }
    }

    const fs::path staging_path =
        to_stdout ? make_temp_path_for(fs::temp_directory_path() / "nanozip_stdout")
                  : make_temp_path_for(fs::path(output_path));

    auto res = compress_stream_to_file(from_stdin ? std::cin : file_in, known_size, has_known_size,
                                       staging_path, effective);
    if (!res.ok()) {
        return res;
    }

    if (to_stdout) {
        std::ifstream staged_in(staging_path, std::ios::binary);
        std::array<char, 65536> copy_buf{};
        while (staged_in.good()) {
            staged_in.read(copy_buf.data(), static_cast<std::streamsize>(copy_buf.size()));
            const std::streamsize got = staged_in.gcount();
            if (got > 0) {
                std::cout.write(copy_buf.data(), got);
                if (!std::cout.good()) {
                    staged_in.close();
                    std::error_code rm_ec;
                    fs::remove(staging_path, rm_ec);
                    return Result<Stats>::failure(ErrorCode::WriteError,
                                                 "Failed writing compressed stream to stdout");
                }
            }
        }
        std::cout.flush();
        staged_in.close();
        std::error_code rm_ec;
        fs::remove(staging_path, rm_ec);
        return res;
    }

    std::error_code ec;
    fs::rename(staging_path, fs::path(output_path), ec);
    if (ec) {
        std::error_code rm_ec;
        fs::remove(staging_path, rm_ec);
        return Result<Stats>::failure(ErrorCode::WriteError,
                                     "Failed moving output file into place: " + ec.message());
    }
    return res;
}

Result<Stats> Container::decompress_file(const std::string& input_path,
                                         const std::string& output_path,
                                         const DecompressOptions& options) {
    const bool from_stdin = (input_path == "-");
    const bool to_stdout = (output_path == "-");

    std::ifstream file_in;
    uint64_t fsize = 0;
    bool has_known_size = false;

    if (!from_stdin) {
        std::error_code ec;
        if (!fs::exists(input_path, ec)) {
            return Result<Stats>::failure(ErrorCode::FileNotFound,
                                         "Input file does not exist: " + input_path);
        }
        file_in.open(input_path, std::ios::binary | std::ios::ate);
        if (!file_in.is_open()) {
            return Result<Stats>::failure(ErrorCode::ReadError,
                                         "Cannot open input file: " + input_path);
        }
        const std::streamoff fsize_off = file_in.tellg();
        if (fsize_off < 0) {
            return Result<Stats>::failure(ErrorCode::ReadError, "Cannot determine input file size");
        }
        fsize = static_cast<uint64_t>(fsize_off);
        has_known_size = true;
        file_in.seekg(0, std::ios::beg);
    }

    std::istream& in_stream = from_stdin ? std::cin : file_in;

    if (to_stdout) {
        auto res = decode_stream(in_stream, has_known_size, fsize, &std::cout, nullptr, options);
        if (res.ok()) {
            std::cout.flush();
        }
        return res;
    }

    const fs::path out_fs(output_path);
    const fs::path tmp_fs = make_temp_path_for(out_fs);
    auto cleanup_tmp = [&tmp_fs]() {
        std::error_code rm_ec;
        fs::remove(tmp_fs, rm_ec);
    };

    Result<Stats> res = Result<Stats>::failure(ErrorCode::WriteError, "Unreachable");
    {
        std::ofstream out(tmp_fs, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) {
            return Result<Stats>::failure(ErrorCode::WriteError,
                                         "Cannot create output file: " + output_path);
        }
        res = decode_stream(in_stream, has_known_size, fsize, &out, nullptr, options);
        if (!res.ok()) {
            out.close();
            cleanup_tmp();
            return res;
        }
        out.flush();
        if (!out.good()) {
            out.close();
            cleanup_tmp();
            return Result<Stats>::failure(ErrorCode::WriteError, "Failed flushing output file");
        }
    }

    std::error_code ec;
    fs::rename(tmp_fs, out_fs, ec);
    if (ec) {
        cleanup_tmp();
        return Result<Stats>::failure(ErrorCode::WriteError,
                                     "Failed moving output file into place: " + ec.message());
    }
    return res;
}

Result<Stats> Container::verify_file(const std::string& nzip_path,
                                     const DecompressOptions& options) {
    if (nzip_path == "-") {
        return decode_stream(std::cin, false, 0, nullptr, nullptr, options);
    }

    std::error_code ec;
    if (!fs::exists(nzip_path, ec)) {
        return Result<Stats>::failure(ErrorCode::FileNotFound,
                                     "File does not exist: " + nzip_path);
    }

    std::ifstream in(nzip_path, std::ios::binary | std::ios::ate);
    if (!in.is_open()) {
        return Result<Stats>::failure(ErrorCode::ReadError, "Cannot open file: " + nzip_path);
    }
    const std::streamoff fsize_off = in.tellg();
    if (fsize_off < 0) {
        return Result<Stats>::failure(ErrorCode::ReadError, "Cannot determine file size");
    }
    in.seekg(0, std::ios::beg);
    return decode_stream(in, true, static_cast<uint64_t>(fsize_off), nullptr, nullptr, options);
}

Result<Stats> Container::inspect_file(const std::string& nzip_path,
                                      const DecompressOptions& options) {
    std::error_code ec;
    if (!fs::exists(nzip_path, ec)) {
        return Result<Stats>::failure(ErrorCode::FileNotFound,
                                     "File does not exist: " + nzip_path);
    }

    std::ifstream in(nzip_path, std::ios::binary | std::ios::ate);
    if (!in.is_open()) {
        return Result<Stats>::failure(ErrorCode::ReadError, "Cannot open file: " + nzip_path);
    }
    const std::streamoff fsize_off = in.tellg();
    if (fsize_off < 0) {
        return Result<Stats>::failure(ErrorCode::ReadError, "Cannot determine file size");
    }
    in.seekg(0, std::ios::beg);
    const uint64_t fsize = static_cast<uint64_t>(fsize_off);

    auto hdr_res = parse_and_validate_header(in, true, fsize, options);
    if (!hdr_res.ok()) {
        return Result<Stats>::failure(hdr_res.error());
    }
    const NzipHeader& h = hdr_res.value();

    Stats stats;
    stats.original_size = h.orig_size;
    stats.compressed_size = fsize;
    stats.algo = h.algo;
    stats.block_size = h.block_size;
    stats.block_count = h.block_count;
    stats.orig_crc32 = h.orig_crc32;
    stats.stored_fallback = ((h.flags & kFlagAllStored) != 0) || (h.algo == 0);
    stats.encrypted = (h.flags & kFlagEncrypted) != 0;
    stats.rle = (h.flags & kFlagRle) != 0;
    stats.has_metadata = h.has_metadata;
    stats.filename = h.filename;
    stats.mtime = h.mtime;
    stats.finalize_derived();
    return Result<Stats>::success(std::move(stats));
}

Result<std::vector<uint8_t>> Container::compress_bytes(const std::vector<uint8_t>& raw,
                                                       const CompressOptions& options) {
    const uint32_t block_size = (options.block_size == 0) ? kDefaultBlockSize : options.block_size;
    const bool encrypted = !options.password.empty();

    NzipHeader header;
    header.version = kFormatVersion;
    header.algo = static_cast<uint8_t>(options.algo);
    if (encrypted) {
        header.flags |= kFlagEncrypted;
    }
    if (options.rle) {
        header.flags |= kFlagRle;
    }
    header.orig_size = raw.size();
    header.block_size = block_size;
    header.orig_crc32 = Crc32::compute(raw);
    if (options.include_metadata) {
        header.flags |= kFlagMetadata;
        header.has_metadata = true;
        header.filename = sanitize_filename(options.filename);
        header.mtime = options.mtime;
    }

    const uint32_t block_count =
        raw.empty() ? 0U : static_cast<uint32_t>(((raw.size() - 1ULL) / block_size) + 1ULL);
    header.block_count = block_count;

    const uint32_t threads = resolve_threads(options.threads);
    std::vector<EncodedBlockOut> encoded_blocks(block_count);

    if (threads > 1 && block_count > 1) {
        ThreadPool pool(threads);
        std::vector<std::future<EncodedBlockOut>> futs;
        futs.reserve(block_count);
        for (uint32_t b = 0; b < block_count; ++b) {
            const std::size_t off = static_cast<std::size_t>(b) * block_size;
            const std::size_t chunk = std::min<std::size_t>(block_size, raw.size() - off);
            const uint8_t* ptr = raw.data() + off;
            const Algo algo = options.algo;
            const bool use_rle = options.rle;
            futs.push_back(pool.submit([ptr, chunk, algo, use_rle]() {
                return encode_block(ptr, chunk, algo, use_rle, false);
            }));
        }
        for (uint32_t b = 0; b < block_count; ++b) {
            encoded_blocks[b] = futs[b].get();
        }
    } else {
        for (uint32_t b = 0; b < block_count; ++b) {
            const std::size_t off = static_cast<std::size_t>(b) * block_size;
            const std::size_t chunk = std::min<std::size_t>(block_size, raw.size() - off);
            encoded_blocks[b] =
                encode_block(raw.data() + off, chunk, options.algo, options.rle, false);
        }
    }

    bool all_stored = true;
    std::size_t total_blocks_bytes = 0;
    for (const auto& blk : encoded_blocks) {
        if (blk.type != BlockType::Stored) {
            all_stored = false;
        }
        total_blocks_bytes += blk.serialized.size();
    }
    if (block_count > 0 && all_stored) {
        header.flags |= kFlagAllStored;
    }

    std::vector<uint8_t> out = serialize_header_with_crc(header);
    if (encrypted) {
        CryptoStreamWriter enc_writer;
        auto enc_init = enc_writer.init(options.password, options.kdf_preset);
        if (!enc_init.ok()) {
            return Result<std::vector<uint8_t>>::failure(enc_init.error());
        }
        const std::vector<uint8_t> enc_hdr_bytes = enc_init.value().serialize();
        out.insert(out.end(), enc_hdr_bytes.begin(), enc_hdr_bytes.end());
        if (block_count == 0) {
            auto sealed_res = enc_writer.seal_chunk(std::vector<uint8_t>{}, true);
            if (!sealed_res.ok()) {
                return Result<std::vector<uint8_t>>::failure(sealed_res.error());
            }
            put_u32_le(out, static_cast<uint32_t>(sealed_res.value().size()));
            out.insert(out.end(), sealed_res.value().begin(), sealed_res.value().end());
        } else {
            for (uint32_t b = 0; b < block_count; ++b) {
                const bool is_final = (b + 1 == block_count);
                auto sealed_res = enc_writer.seal_chunk(encoded_blocks[b].serialized, is_final);
                if (!sealed_res.ok()) {
                    return Result<std::vector<uint8_t>>::failure(sealed_res.error());
                }
                put_u32_le(out, static_cast<uint32_t>(sealed_res.value().size()));
                out.insert(out.end(), sealed_res.value().begin(), sealed_res.value().end());
            }
        }
    } else {
        out.reserve(out.size() + total_blocks_bytes + kFooterBytes);
        for (const auto& blk : encoded_blocks) {
            out.insert(out.end(), blk.serialized.begin(), blk.serialized.end());
        }
    }
    out.insert(out.end(), kFooter, kFooter + kFooterBytes);
    return Result<std::vector<uint8_t>>::success(std::move(out));
}

Result<std::vector<uint8_t>> Container::decompress_bytes(const std::vector<uint8_t>& nzip_data,
                                                         const DecompressOptions& options) {
    std::string raw_str(reinterpret_cast<const char*>(nzip_data.data()), nzip_data.size());
    std::istringstream iss(raw_str, std::ios::binary);
    std::vector<uint8_t> decoded;
    auto res = decode_stream(iss, true, nzip_data.size(), nullptr, &decoded, options);
    if (!res.ok()) {
        return Result<std::vector<uint8_t>>::failure(res.error());
    }
    return Result<std::vector<uint8_t>>::success(std::move(decoded));
}

}  // namespace nanozip
