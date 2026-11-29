#pragma once

#include "nanozip/errors.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace nanozip {

enum class KdfPreset : uint32_t {
    Interactive = 1,
    Moderate = 2
};

struct EncryptionHeader {
    static constexpr std::size_t kSaltBytes = 16;
    static constexpr std::size_t kStreamHeaderBytes = 24;
    static constexpr std::size_t kSerializedBytes = kSaltBytes + 4 + kStreamHeaderBytes;  // 44

    std::array<uint8_t, kSaltBytes> salt{};
    uint32_t params_id = static_cast<uint32_t>(KdfPreset::Interactive);
    std::array<uint8_t, kStreamHeaderBytes> stream_header{};

    [[nodiscard]] std::vector<uint8_t> serialize() const;
    [[nodiscard]] static Result<EncryptionHeader> deserialize(const uint8_t* data, std::size_t len);
};

class CryptoStreamWriter {
public:
    CryptoStreamWriter();
    ~CryptoStreamWriter();
    CryptoStreamWriter(const CryptoStreamWriter&) = delete;
    CryptoStreamWriter& operator=(const CryptoStreamWriter&) = delete;

    [[nodiscard]] Result<EncryptionHeader> init(const std::string& password,
                                                KdfPreset preset = KdfPreset::Interactive);
    [[nodiscard]] Result<std::vector<uint8_t>> seal_chunk(const std::vector<uint8_t>& plain,
                                                          bool is_final);

    static constexpr std::size_t kAuthTagBytes = 17;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

class CryptoStreamReader {
public:
    CryptoStreamReader();
    ~CryptoStreamReader();
    CryptoStreamReader(const CryptoStreamReader&) = delete;
    CryptoStreamReader& operator=(const CryptoStreamReader&) = delete;

    [[nodiscard]] Result<void> init(const std::string& password, const EncryptionHeader& header);
    [[nodiscard]] Result<std::vector<uint8_t>> open_chunk(const std::vector<uint8_t>& cipher,
                                                          bool expect_final);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

void secure_zero(std::string& s) noexcept;

}  // namespace nanozip
