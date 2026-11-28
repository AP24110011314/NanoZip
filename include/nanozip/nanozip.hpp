#pragma once

#include "nanozip/container.hpp"
#include "nanozip/errors.hpp"
#include "nanozip/huffman.hpp"
#include "nanozip/stats.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace nanozip {

inline constexpr const char* kVersion = "1.0.0";
inline constexpr int kDefaultPort = 8080;

[[nodiscard]] const char* version() noexcept;

struct EncodedBuffer {
    CodeLengths lengths{};
    uint64_t orig_size = 0;
    uint64_t bit_count = 0;
    std::vector<uint8_t> packed;
};

[[nodiscard]] EncodedBuffer encode_buffer(const uint8_t* data, std::size_t size);
[[nodiscard]] EncodedBuffer encode_buffer(const std::vector<uint8_t>& data);
[[nodiscard]] Result<std::vector<uint8_t>> decode_buffer(const EncodedBuffer& encoded);

// Phase 1 temporary binary file wrapper (replaced by .nzip Container in Phase 2).
[[nodiscard]] Result<void> compress_file_v0(const std::string& input_path,
                                            const std::string& output_path);
[[nodiscard]] Result<void> decompress_file_v0(const std::string& input_path,
                                              const std::string& output_path);

}  // namespace nanozip
