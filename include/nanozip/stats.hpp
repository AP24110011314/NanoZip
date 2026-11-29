#pragma once

#include <cstdint>
#include <string>

namespace nanozip {

struct Stats {
    uint64_t original_size = 0;
    uint64_t compressed_size = 0;
    int64_t space_saved = 0;
    double percent_saved = 0.0;
    double ratio = 0.0;
    double bits_per_byte = 0.0;

    double entropy = 0.0;
    double avg_code_length = 0.0;
    double efficiency = 0.0;

    uint8_t algo = 1;
    uint32_t block_size = 0;
    uint32_t block_count = 0;
    uint32_t orig_crc32 = 0;
    bool stored_fallback = false;
    bool encrypted = false;
    bool rle = false;

    bool has_metadata = false;
    std::string filename;
    int64_t mtime = 0;

    double duration_ms = 0.0;
    double throughput_mbps = 0.0;

    void finalize_derived() noexcept;
    [[nodiscard]] static std::string algo_name(uint8_t algo, bool stored_fallback = false);
    [[nodiscard]] static std::string format_bytes(uint64_t bytes);
};

}  // namespace nanozip
