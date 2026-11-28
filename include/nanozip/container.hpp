#pragma once

#include "nanozip/errors.hpp"
#include "nanozip/stats.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace nanozip {

enum class Algo : uint8_t {
    Stored = 0,
    Huffman = 1,
    Lz77h = 2,
    Adaptive = 3
};

enum class BlockType : uint8_t {
    Stored = 0,
    Huffman = 1,
    SingleSymbol = 2,
    Lz77h = 3
};

inline constexpr uint8_t kFormatVersion = 1;
inline constexpr uint8_t kFlagAllStored = 0x01;
inline constexpr uint8_t kFlagEncrypted = 0x02;
inline constexpr uint8_t kFlagRle = 0x04;
inline constexpr uint8_t kFlagMetadata = 0x08;
inline constexpr uint8_t kFlagReservedMask = 0xF0;

inline constexpr uint32_t kDefaultBlockSize = 1024U * 1024U;  // 1 MiB
inline constexpr uint16_t kMaxMetadataNameLen = 1024U;

struct NzipHeader {
    uint8_t version = kFormatVersion;
    uint8_t flags = 0;
    uint8_t algo = static_cast<uint8_t>(Algo::Huffman);
    uint8_t reserved = 0;
    uint64_t orig_size = 0;
    uint32_t block_size = kDefaultBlockSize;
    uint32_t block_count = 0;
    uint32_t orig_crc32 = 0;

    bool has_metadata = false;
    std::string filename;
    int64_t mtime = 0;
    uint32_t header_crc32 = 0;
};

struct CompressOptions {
    Algo algo = Algo::Huffman;
    uint32_t block_size = kDefaultBlockSize;
    bool include_metadata = false;
    std::string filename;
    int64_t mtime = 0;
};

struct DecompressOptions {
    uint64_t max_output_bytes = 4ULL * 1024ULL * 1024ULL * 1024ULL;  // 4 GiB
    uint32_t max_block_bytes = 64U * 1024U * 1024U;                  // 64 MiB
};

class Container {
public:
    static constexpr std::size_t kFixedHeaderBytes = 28;
    static constexpr std::size_t kHeaderCrcBytes = 4;
    static constexpr std::size_t kBlockHeaderBytes = 9;
    static constexpr std::size_t kFooterBytes = 4;
    static constexpr std::size_t kMinFileBytes = kFixedHeaderBytes + kHeaderCrcBytes + kFooterBytes;

    [[nodiscard]] static Result<Stats> compress_file(const std::string& input_path,
                                                     const std::string& output_path,
                                                     const CompressOptions& options = {});

    [[nodiscard]] static Result<Stats> decompress_file(const std::string& input_path,
                                                       const std::string& output_path,
                                                       const DecompressOptions& options = {});

    [[nodiscard]] static Result<Stats> verify_file(const std::string& nzip_path,
                                                   const DecompressOptions& options = {});

    [[nodiscard]] static Result<Stats> inspect_file(const std::string& nzip_path,
                                                    const DecompressOptions& options = {});

    [[nodiscard]] static Result<std::vector<uint8_t>> compress_bytes(
        const std::vector<uint8_t>& raw, const CompressOptions& options = {});

    [[nodiscard]] static Result<std::vector<uint8_t>> decompress_bytes(
        const std::vector<uint8_t>& nzip_data, const DecompressOptions& options = {});

    [[nodiscard]] static std::string sanitize_filename(const std::string& raw_name);
};

}  // namespace nanozip
