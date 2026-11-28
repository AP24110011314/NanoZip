#include "nanozip/container.hpp"

#include "nanozip/analyzer.hpp"
#include "nanozip/bitio.hpp"
#include "nanozip/canonical.hpp"
#include "nanozip/crc32.hpp"
#include "nanozip/huffman.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>

namespace nanozip {

namespace fs = std::filesystem;

namespace {

constexpr uint8_t kMagic[4] = {'N', 'Z', 'I', 'P'};
constexpr uint8_t kFooter[4] = {'N', 'Z', 'E', 'D'};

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
    std::vector<uint8_t> payload;
    double weighted_bits = 0.0;
};

EncodedBlockOut encode_block(const uint8_t* data, std::size_t len, Algo algo) {
    EncodedBlockOut out;
    if (len == 0) {
        return out;
    }

    if (algo == Algo::Stored) {
        out.type = BlockType::Stored;
        out.payload.assign(data, data + len);
        out.weighted_bits = static_cast<double>(len) * 8.0;
        return out;
    }

    const Frequencies freq = Analyzer::analyze(data, len);

    // Single distinct symbol (>1 bytes) uses SingleSymbol block (1 byte payload).
    if (freq.unique_symbols == 1) {
        if (len > 1) {
            out.type = BlockType::SingleSymbol;
            out.payload.push_back(data[0]);
            out.weighted_bits = 0.0;
            return out;
        }
        out.type = BlockType::Stored;
        out.payload.assign(data, data + len);
        out.weighted_bits = 8.0;
        return out;
    }

    // Huffman coding (length-limited to 15 bits for 4-bit dense/sparse tables).
    const CodeLengths lengths = HuffmanBuilder::build_length_limited(freq, 15);
    auto codes_res = CanonicalCoder::build_codes(lengths);
    if (!codes_res.ok()) {
        out.type = BlockType::Stored;
        out.payload.assign(data, data + len);
        out.weighted_bits = static_cast<double>(len) * 8.0;
        return out;
    }
    const CodeTable& codes = codes_res.value();

    BitWriter writer;
    for (std::size_t i = 0; i < len; ++i) {
        const CanonicalCode& c = codes[data[i]];
        writer.write_bits(c.code, c.length);
    }
    writer.flush();

    const uint64_t bit_count = writer.bit_count();
    if (bit_count > std::numeric_limits<uint32_t>::max()) {
        out.type = BlockType::Stored;
        out.payload.assign(data, data + len);
        out.weighted_bits = static_cast<double>(len) * 8.0;
        return out;
    }

    const std::vector<uint8_t>& packed = writer.bytes();

    // Pick dense (128 B) vs sparse (1 + 2 * unique_symbols B).
    const bool use_sparse = (freq.unique_symbols <= 63);
    const std::size_t table_bytes = use_sparse ? (1 + 2 * freq.unique_symbols) : 128;
    const std::size_t huff_payload_len = 1 + table_bytes + 4 + packed.size();

    // Stored-mode fallback if packed payload does not save space.
    if (huff_payload_len >= len) {
        out.type = BlockType::Stored;
        out.payload.assign(data, data + len);
        out.weighted_bits = static_cast<double>(len) * 8.0;
        return out;
    }

    out.type = BlockType::Huffman;
    out.payload.reserve(huff_payload_len);
    out.payload.push_back(use_sparse ? 1U : 0U);

    if (use_sparse) {
        out.payload.push_back(static_cast<uint8_t>(freq.unique_symbols - 1));
        for (uint16_t sym = 0; sym < 256; ++sym) {
            if (lengths[sym] > 0) {
                out.payload.push_back(static_cast<uint8_t>(sym));
                out.payload.push_back(lengths[sym]);
            }
        }
    } else {
        for (std::size_t i = 0; i < 128; ++i) {
            const uint8_t hi = lengths[2 * i];
            const uint8_t lo = lengths[2 * i + 1];
            out.payload.push_back(static_cast<uint8_t>((hi << 4U) | (lo & 0x0FU)));
        }
    }

    put_u32_le(out.payload, static_cast<uint32_t>(bit_count));
    out.payload.insert(out.payload.end(), packed.begin(), packed.end());
    out.weighted_bits = static_cast<double>(bit_count);
    return out;
}

void append_block(std::vector<uint8_t>& dst, BlockType type, uint32_t raw_len,
                  const std::vector<uint8_t>& payload) {
    dst.push_back(static_cast<uint8_t>(type));
    put_u32_le(dst, raw_len);
    put_u32_le(dst, static_cast<uint32_t>(payload.size()));
    dst.insert(dst.end(), payload.begin(), payload.end());
}

Result<NzipHeader> parse_and_validate_header(std::istream& in, uint64_t file_size,
                                             const DecompressOptions& options) {
    if (file_size < 4) {
        return Result<NzipHeader>::failure(ErrorCode::Truncated, "File is too small to be .nzip",
                                           "The file appears empty or truncated.");
    }

    uint8_t fixed[Container::kFixedHeaderBytes]{};
    if (!in.read(reinterpret_cast<char*>(fixed), 4)) {
        return Result<NzipHeader>::failure(ErrorCode::ReadError, "Failed to read file magic");
    }
    if (std::memcmp(fixed, kMagic, 4) != 0) {
        return Result<NzipHeader>::failure(ErrorCode::BadMagic, "Not a NanoZip (.nzip) file",
                                           "Expected NZIP magic header.");
    }

    if (file_size < Container::kMinFileBytes) {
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

    // FILE_FORMAT.md §8 step 2: version supported; reserved bytes zero.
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

    // Collect exact header bytes for header CRC-32 calculation.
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

        if (Container::kFixedHeaderBytes + 2 + name_len + 8 + Container::kHeaderCrcBytes +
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

    // FILE_FORMAT.md §8 step 3: Header CRC verified before trusting any size field.
    const uint32_t computed_hcrc = Crc32::compute(header_bytes);
    if (computed_hcrc != h.header_crc32) {
        return Result<NzipHeader>::failure(ErrorCode::HeaderCorrupt, "Header CRC-32 mismatch",
                                           "The .nzip header is corrupted.");
    }

    // Reject invalid path characters in metadata filename if present.
    if (h.has_metadata) {
        for (unsigned char c : h.filename) {
            if (c == '/' || c == '\\' || c == '\0') {
                return Result<NzipHeader>::failure(ErrorCode::HeaderCorrupt,
                                                   "Metadata filename contains invalid characters");
            }
        }
    }

    // Check unsupported features (verified after header CRC).
    if ((h.flags & kFlagEncrypted) != 0) {
        return Result<NzipHeader>::failure(ErrorCode::UnsupportedType,
                                           "Encrypted .nzip files require Phase 7 support");
    }
    if ((h.flags & kFlagRle) != 0) {
        return Result<NzipHeader>::failure(ErrorCode::UnsupportedType,
                                           "RLE pre-pass is not supported in this version");
    }
    if (h.algo > static_cast<uint8_t>(Algo::Adaptive)) {
        return Result<NzipHeader>::failure(ErrorCode::HeaderCorrupt, "Unknown algorithm id");
    }
    if (h.algo == static_cast<uint8_t>(Algo::Lz77h) ||
        h.algo == static_cast<uint8_t>(Algo::Adaptive)) {
        return Result<NzipHeader>::failure(ErrorCode::UnsupportedType,
                                           "Algorithm not yet supported in this version");
    }

    // FILE_FORMAT.md §8 step 4: Size sanity checks before any allocation.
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
        if (h.block_count != expected_blocks) {
            return Result<NzipHeader>::failure(
                ErrorCode::HeaderCorrupt, "Block count inconsistent with original and block sizes");
        }
        const uint64_t consumed = header_bytes.size() + Container::kHeaderCrcBytes;
        const uint64_t remaining = (file_size > consumed) ? (file_size - consumed) : 0ULL;
        if (remaining < Container::kFooterBytes ||
            static_cast<uint64_t>(h.block_count) * Container::kBlockHeaderBytes >
                remaining - Container::kFooterBytes) {
            return Result<NzipHeader>::failure(ErrorCode::Truncated,
                                               "File truncated before declared block headers");
        }
    }

    return Result<NzipHeader>::success(std::move(h));
}

Result<std::vector<uint8_t>> decode_block_payload(uint8_t block_type, uint32_t raw_len,
                                                  const std::vector<uint8_t>& payload) {
    if (block_type == static_cast<uint8_t>(BlockType::Stored)) {
        if (payload.size() != raw_len) {
            return Result<std::vector<uint8_t>>::failure(ErrorCode::DataCorrupt,
                                                         "Stored block length mismatch");
        }
        return Result<std::vector<uint8_t>>::success(payload);
    }

    if (block_type == static_cast<uint8_t>(BlockType::SingleSymbol)) {
        if (payload.size() != 1 || raw_len == 0) {
            return Result<std::vector<uint8_t>>::failure(ErrorCode::DataCorrupt,
                                                         "Invalid single-symbol block");
        }
        return Result<std::vector<uint8_t>>::success(std::vector<uint8_t>(raw_len, payload[0]));
    }

    if (block_type == static_cast<uint8_t>(BlockType::Huffman)) {
        if (payload.size() < 1 + 4) {
            return Result<std::vector<uint8_t>>::failure(ErrorCode::DataCorrupt,
                                                         "Truncated Huffman block header");
        }
        const uint8_t table_mode = payload[0];
        std::size_t pos = 1;
        CodeLengths lengths{};

        if (table_mode == 0) {
            // Dense: 128 bytes (256 nibbles, high nibble first)
            if (payload.size() < pos + 128 + 4) {
                return Result<std::vector<uint8_t>>::failure(ErrorCode::DataCorrupt,
                                                             "Truncated dense Huffman table");
            }
            for (std::size_t i = 0; i < 128; ++i) {
                const uint8_t b = payload[pos + i];
                lengths[2 * i] = static_cast<uint8_t>((b >> 4U) & 0x0FU);
                lengths[2 * i + 1] = static_cast<uint8_t>(b & 0x0FU);
            }
            pos += 128;
        } else if (table_mode == 1) {
            // Sparse: 1 byte (count - 1), then count * (sym u8, len u8)
            if (payload.size() < pos + 1) {
                return Result<std::vector<uint8_t>>::failure(ErrorCode::DataCorrupt,
                                                             "Truncated sparse Huffman count");
            }
            const uint16_t count = static_cast<uint16_t>(payload[pos++]) + 1U;
            if (count < 2 || payload.size() < pos + static_cast<std::size_t>(count) * 2 + 4) {
                return Result<std::vector<uint8_t>>::failure(ErrorCode::DataCorrupt,
                                                             "Invalid sparse Huffman table");
            }
            std::array<bool, 256> seen{};
            for (uint16_t i = 0; i < count; ++i) {
                const uint8_t sym = payload[pos++];
                const uint8_t len = payload[pos++];
                if (len == 0 || len > 15 || seen[sym]) {
                    return Result<std::vector<uint8_t>>::failure(
                        ErrorCode::DataCorrupt, "Invalid or duplicate entry in sparse table");
                }
                seen[sym] = true;
                lengths[sym] = len;
            }
        } else {
            return Result<std::vector<uint8_t>>::failure(ErrorCode::DataCorrupt,
                                                         "Unknown Huffman table mode");
        }

        uint16_t non_zero = 0;
        for (uint8_t len : lengths) {
            if (len > 15) {
                return Result<std::vector<uint8_t>>::failure(ErrorCode::DataCorrupt,
                                                             "Code length exceeds 15 bits");
            }
            if (len > 0) {
                ++non_zero;
            }
        }
        if (non_zero < 2) {
            return Result<std::vector<uint8_t>>::failure(
                ErrorCode::DataCorrupt, "Huffman block must have at least 2 symbols");
        }

        const uint32_t bit_count = get_u32_le(payload.data() + pos);
        pos += 4;
        const std::size_t packed_bytes = (static_cast<std::size_t>(bit_count) + 7U) / 8U;
        if (pos + packed_bytes != payload.size()) {
            return Result<std::vector<uint8_t>>::failure(
                ErrorCode::DataCorrupt, "Huffman block payload length mismatches bit count");
        }

        auto dt_res = DecodeTable::build(lengths);
        if (!dt_res.ok()) {
            return Result<std::vector<uint8_t>>::failure(dt_res.error());
        }

        BitReader reader(payload.data() + pos, packed_bytes, bit_count);
        return dt_res.value().decode(reader, raw_len);
    }

    if (block_type == static_cast<uint8_t>(BlockType::Lz77h)) {
        return Result<std::vector<uint8_t>>::failure(ErrorCode::UnsupportedType,
                                                     "lz77h block type requires Phase 7");
    }

    return Result<std::vector<uint8_t>>::failure(ErrorCode::DataCorrupt, "Unknown block type");
}

Result<Stats> decode_stream(std::istream& in, uint64_t file_size, std::ostream* out_stream,
                            std::vector<uint8_t>* out_vec, const DecompressOptions& options) {
    const auto t0 = std::chrono::steady_clock::now();

    auto hdr_res = parse_and_validate_header(in, file_size, options);
    if (!hdr_res.ok()) {
        return Result<Stats>::failure(hdr_res.error());
    }
    const NzipHeader& h = hdr_res.value();

    uint64_t total_decoded = 0;
    uint32_t running_crc = Crc32::kInitial;
    std::vector<uint8_t> payload_buf;

    for (uint32_t b = 0; b < h.block_count; ++b) {
        uint8_t bh[Container::kBlockHeaderBytes]{};
        if (!in.read(reinterpret_cast<char*>(bh), Container::kBlockHeaderBytes)) {
            return Result<Stats>::failure(ErrorCode::Truncated, "Truncated block header");
        }
        const uint8_t btype = bh[0];
        const uint32_t raw_len = get_u32_le(bh + 1);
        const uint32_t payload_len = get_u32_le(bh + 5);

        if (raw_len == 0 || raw_len > h.block_size || raw_len > options.max_block_bytes ||
            raw_len > h.orig_size - total_decoded) {
            return Result<Stats>::failure(ErrorCode::DataCorrupt, "Invalid block raw_len");
        }
        if (payload_len > options.max_block_bytes + 512U) {
            return Result<Stats>::failure(ErrorCode::SizeLimit,
                                          "Block payload exceeds safety limit");
        }

        const std::streamoff cur_pos = in.tellg();
        if (cur_pos < 0 || static_cast<uint64_t>(cur_pos) + payload_len + Container::kFooterBytes >
                               file_size) {
            return Result<Stats>::failure(ErrorCode::Truncated, "File truncated inside block");
        }

        payload_buf.resize(payload_len);
        if (payload_len > 0 && !in.read(reinterpret_cast<char*>(payload_buf.data()), payload_len)) {
            return Result<Stats>::failure(ErrorCode::Truncated, "Failed reading block payload");
        }

        auto block_res = decode_block_payload(btype, raw_len, payload_buf);
        if (!block_res.ok()) {
            return Result<Stats>::failure(block_res.error());
        }
        const auto& decoded = block_res.value();
        running_crc = Crc32::update(running_crc, decoded.data(), decoded.size());
        total_decoded += decoded.size();

        if (out_vec != nullptr) {
            out_vec->insert(out_vec->end(), decoded.begin(), decoded.end());
        }
        if (out_stream != nullptr && !decoded.empty()) {
            out_stream->write(reinterpret_cast<const char*>(decoded.data()),
                              static_cast<std::streamsize>(decoded.size()));
            if (!out_stream->good()) {
                return Result<Stats>::failure(ErrorCode::WriteError,
                                              "Failed writing decompressed output");
            }
        }
    }

    if (total_decoded != h.orig_size) {
        return Result<Stats>::failure(ErrorCode::DataCorrupt,
                                      "Decoded byte count does not match header orig_size");
    }

    uint8_t footer[Container::kFooterBytes]{};
    if (!in.read(reinterpret_cast<char*>(footer), Container::kFooterBytes) ||
        std::memcmp(footer, kFooter, Container::kFooterBytes) != 0) {
        return Result<Stats>::failure(ErrorCode::Truncated, "Missing or invalid NZED footer");
    }

    if (running_crc != h.orig_crc32) {
        return Result<Stats>::failure(ErrorCode::DataCorrupt, "Payload CRC-32 mismatch",
                                           "The compressed data is corrupted.");
    }

    const auto t1 = std::chrono::steady_clock::now();
    Stats stats;
    stats.original_size = h.orig_size;
    stats.compressed_size = file_size;
    stats.algo = h.algo;
    stats.block_size = h.block_size;
    stats.block_count = h.block_count;
    stats.orig_crc32 = h.orig_crc32;
    stats.stored_fallback = ((h.flags & kFlagAllStored) != 0) || (h.algo == 0);
    stats.has_metadata = h.has_metadata;
    stats.filename = h.filename;
    stats.mtime = h.mtime;
    stats.duration_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    stats.finalize_derived();
    return Result<Stats>::success(std::move(stats));
}

fs::path make_temp_path_for(const fs::path& target) {
    static uint64_t counter = 0;
    ++counter;
    const auto now_ns = std::chrono::steady_clock::now().time_since_epoch().count();
    return target.string() + ".nanozip.tmp." + std::to_string(now_ns) + "." +
           std::to_string(counter);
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
    const auto t0 = std::chrono::steady_clock::now();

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

    if (options.algo == Algo::Lz77h || options.algo == Algo::Adaptive) {
        return Result<Stats>::failure(ErrorCode::UnsupportedType,
                                     "Requested algorithm is not yet supported in this version");
    }

    std::ifstream in(input_path, std::ios::binary);
    if (!in.is_open()) {
        return Result<Stats>::failure(ErrorCode::ReadError,
                                     "Cannot open input file: " + input_path);
    }

    const uint32_t block_size = (options.block_size == 0) ? kDefaultBlockSize : options.block_size;

    NzipHeader header;
    header.version = kFormatVersion;
    header.algo = static_cast<uint8_t>(options.algo);
    header.block_size = block_size;
    if (options.include_metadata) {
        header.flags |= kFlagMetadata;
        header.has_metadata = true;
        header.filename = sanitize_filename(options.filename.empty() ? input_path : options.filename);
        header.mtime = options.mtime;
    }

    const std::vector<uint8_t> placeholder = serialize_header_with_crc(header);

    const fs::path out_fs(output_path);
    const fs::path tmp_fs = make_temp_path_for(out_fs);

    auto cleanup_tmp = [&tmp_fs]() {
        std::error_code rm_ec;
        fs::remove(tmp_fs, rm_ec);
    };

    {
        std::fstream out(tmp_fs, std::ios::binary | std::ios::in | std::ios::out | std::ios::trunc);
        if (!out.is_open()) {
            return Result<Stats>::failure(ErrorCode::WriteError,
                                         "Cannot create output file: " + output_path);
        }

        out.write(reinterpret_cast<const char*>(placeholder.data()),
                  static_cast<std::streamsize>(placeholder.size()));
        if (!out.good()) {
            cleanup_tmp();
            return Result<Stats>::failure(ErrorCode::WriteError, "Failed writing output header");
        }

        std::vector<uint8_t> block_buf(block_size);
        std::array<uint64_t, 256> total_counts{};
        uint64_t total_orig = 0;
        uint32_t block_count = 0;
        uint32_t orig_crc = Crc32::kInitial;
        bool all_stored = true;
        double total_coded_bits = 0.0;

        while (in.good()) {
            in.read(reinterpret_cast<char*>(block_buf.data()),
                    static_cast<std::streamsize>(block_size));
            const std::streamsize got = in.gcount();
            if (got <= 0) {
                break;
            }
            const auto ugot = static_cast<std::size_t>(got);
            total_orig += ugot;
            ++block_count;
            orig_crc = Crc32::update(orig_crc, block_buf.data(), ugot);

            for (std::size_t i = 0; i < ugot; ++i) {
                ++total_counts[block_buf[i]];
            }

            const EncodedBlockOut enc_block = encode_block(block_buf.data(), ugot, options.algo);
            if (enc_block.type != BlockType::Stored) {
                all_stored = false;
            }
            total_coded_bits += enc_block.weighted_bits;

            std::vector<uint8_t> serialized_block;
            serialized_block.reserve(kBlockHeaderBytes + enc_block.payload.size());
            append_block(serialized_block, enc_block.type, static_cast<uint32_t>(ugot),
                         enc_block.payload);

            out.write(reinterpret_cast<const char*>(serialized_block.data()),
                      static_cast<std::streamsize>(serialized_block.size()));
            if (!out.good()) {
                cleanup_tmp();
                return Result<Stats>::failure(ErrorCode::WriteError,
                                             "Failed writing compressed block");
            }
        }

        if (in.bad()) {
            cleanup_tmp();
            return Result<Stats>::failure(ErrorCode::ReadError, "Failed while reading input file");
        }

        out.write(reinterpret_cast<const char*>(kFooter), kFooterBytes);
        if (!out.good()) {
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
            cleanup_tmp();
            return Result<Stats>::failure(ErrorCode::WriteError, "Failed finalizing header");
        }

        out.seekg(0, std::ios::end);
        const std::streamoff comp_size = out.tellg();
        out.close();

        fs::rename(tmp_fs, out_fs, ec);
        if (ec) {
            cleanup_tmp();
            return Result<Stats>::failure(ErrorCode::WriteError,
                                         "Failed moving output file into place: " + ec.message());
        }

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
        stats.has_metadata = header.has_metadata;
        stats.filename = header.filename;
        stats.mtime = header.mtime;
        stats.duration_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        stats.finalize_derived();
        return Result<Stats>::success(std::move(stats));
    }
}

Result<Stats> Container::decompress_file(const std::string& input_path,
                                         const std::string& output_path,
                                         const DecompressOptions& options) {
    std::error_code ec;
    if (!fs::exists(input_path, ec)) {
        return Result<Stats>::failure(ErrorCode::FileNotFound,
                                     "Input file does not exist: " + input_path);
    }

    std::ifstream in(input_path, std::ios::binary | std::ios::ate);
    if (!in.is_open()) {
        return Result<Stats>::failure(ErrorCode::ReadError,
                                     "Cannot open input file: " + input_path);
    }
    const std::streamoff fsize_off = in.tellg();
    if (fsize_off < 0) {
        return Result<Stats>::failure(ErrorCode::ReadError, "Cannot determine input file size");
    }
    in.seekg(0, std::ios::beg);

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
        res = decode_stream(in, static_cast<uint64_t>(fsize_off), &out, nullptr, options);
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
    return decode_stream(in, static_cast<uint64_t>(fsize_off), nullptr, nullptr, options);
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

    auto hdr_res = parse_and_validate_header(in, fsize, options);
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
    stats.has_metadata = h.has_metadata;
    stats.filename = h.filename;
    stats.mtime = h.mtime;
    stats.finalize_derived();
    return Result<Stats>::success(std::move(stats));
}

Result<std::vector<uint8_t>> Container::compress_bytes(const std::vector<uint8_t>& raw,
                                                       const CompressOptions& options) {
    if (options.algo == Algo::Lz77h || options.algo == Algo::Adaptive) {
        return Result<std::vector<uint8_t>>::failure(
            ErrorCode::UnsupportedType, "Requested algorithm is not yet supported in this version");
    }
    const uint32_t block_size = (options.block_size == 0) ? kDefaultBlockSize : options.block_size;

    NzipHeader header;
    header.version = kFormatVersion;
    header.algo = static_cast<uint8_t>(options.algo);
    header.orig_size = raw.size();
    header.block_size = block_size;
    header.orig_crc32 = Crc32::compute(raw);
    if (options.include_metadata) {
        header.flags |= kFlagMetadata;
        header.has_metadata = true;
        header.filename = sanitize_filename(options.filename);
        header.mtime = options.mtime;
    }

    std::vector<uint8_t> blocks_buf;
    bool all_stored = true;
    uint32_t block_count = 0;

    std::size_t offset = 0;
    while (offset < raw.size()) {
        const std::size_t chunk = std::min<std::size_t>(block_size, raw.size() - offset);
        const EncodedBlockOut enc = encode_block(raw.data() + offset, chunk, options.algo);
        if (enc.type != BlockType::Stored) {
            all_stored = false;
        }
        append_block(blocks_buf, enc.type, static_cast<uint32_t>(chunk), enc.payload);
        offset += chunk;
        ++block_count;
    }

    header.block_count = block_count;
    if (block_count > 0 && all_stored) {
        header.flags |= kFlagAllStored;
    }

    std::vector<uint8_t> out = serialize_header_with_crc(header);
    out.insert(out.end(), blocks_buf.begin(), blocks_buf.end());
    out.insert(out.end(), kFooter, kFooter + kFooterBytes);
    return Result<std::vector<uint8_t>>::success(std::move(out));
}

Result<std::vector<uint8_t>> Container::decompress_bytes(const std::vector<uint8_t>& nzip_data,
                                                         const DecompressOptions& options) {
    std::string raw_str(reinterpret_cast<const char*>(nzip_data.data()), nzip_data.size());
    std::istringstream iss(raw_str, std::ios::binary);
    std::vector<uint8_t> decoded;
    auto res = decode_stream(iss, nzip_data.size(), nullptr, &decoded, options);
    if (!res.ok()) {
        return Result<std::vector<uint8_t>>::failure(res.error());
    }
    return Result<std::vector<uint8_t>>::success(std::move(decoded));
}

}  // namespace nanozip
