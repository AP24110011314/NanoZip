#include "nanozip/crypto.hpp"

#include <cstring>
#include <mutex>

#ifdef NANOZIP_HAS_SODIUM
#include <sodium.h>
#endif

namespace nanozip {

namespace {

#ifdef NANOZIP_HAS_SODIUM
bool ensure_sodium_init() {
    static std::once_flag once;
    static bool initialized = false;
    std::call_once(once, []() { initialized = (sodium_init() >= 0); });
    return initialized;
}

struct SecretKeyGuard {
    std::array<uint8_t, crypto_secretstream_xchacha20poly1305_KEYBYTES> bytes{};
    ~SecretKeyGuard() { sodium_memzero(bytes.data(), bytes.size()); }
};

Result<void> derive_key(const std::string& password,
                        const std::array<uint8_t, EncryptionHeader::kSaltBytes>& salt,
                        uint32_t params_id, SecretKeyGuard& out_key) {
    if (!ensure_sodium_init()) {
        return Result<void>::failure(ErrorCode::WriteError, "Failed initializing libsodium");
    }
    unsigned long long ops = crypto_pwhash_OPSLIMIT_INTERACTIVE;
    std::size_t mem = crypto_pwhash_MEMLIMIT_INTERACTIVE;
    if (params_id == static_cast<uint32_t>(KdfPreset::Moderate)) {
        ops = crypto_pwhash_OPSLIMIT_MODERATE;
        mem = crypto_pwhash_MEMLIMIT_MODERATE;
    } else if (params_id != static_cast<uint32_t>(KdfPreset::Interactive)) {
        return Result<void>::failure(ErrorCode::HeaderCorrupt, "Unknown Argon2id preset id");
    }

    if (crypto_pwhash(out_key.bytes.data(), out_key.bytes.size(), password.data(), password.size(),
                      salt.data(), ops, mem, crypto_pwhash_ALG_ARGON2ID13) != 0) {
        return Result<void>::failure(ErrorCode::WriteError, "Argon2id key derivation failed");
    }
    return Result<void>::success();
}
#endif

}  // namespace

void secure_zero(std::string& s) noexcept {
    if (!s.empty()) {
#ifdef NANOZIP_HAS_SODIUM
        sodium_memzero(&s[0], s.size());
#else
        volatile char* p = &s[0];
        for (std::size_t i = 0; i < s.size(); ++i) {
            p[i] = 0;
        }
#endif
        s.clear();
    }
}

std::vector<uint8_t> EncryptionHeader::serialize() const {
    std::vector<uint8_t> out;
    out.reserve(kSerializedBytes);
    out.insert(out.end(), salt.begin(), salt.end());
    for (int i = 0; i < 4; ++i) {
        out.push_back(static_cast<uint8_t>((params_id >> (8 * i)) & 0xFFU));
    }
    out.insert(out.end(), stream_header.begin(), stream_header.end());
    return out;
}

Result<EncryptionHeader> EncryptionHeader::deserialize(const uint8_t* data, std::size_t len) {
    if (len < kSerializedBytes) {
        return Result<EncryptionHeader>::failure(ErrorCode::Truncated,
                                                 "Truncated encryption header");
    }
    EncryptionHeader h;
    std::memcpy(h.salt.data(), data, kSaltBytes);
    h.params_id = static_cast<uint32_t>(data[16]) | (static_cast<uint32_t>(data[17]) << 8U) |
                  (static_cast<uint32_t>(data[18]) << 16U) |
                  (static_cast<uint32_t>(data[19]) << 24U);
    std::memcpy(h.stream_header.data(), data + 20, kStreamHeaderBytes);
    return Result<EncryptionHeader>::success(h);
}

#ifdef NANOZIP_HAS_SODIUM

struct CryptoStreamWriter::Impl {
    crypto_secretstream_xchacha20poly1305_state state{};
    bool initialized = false;
    ~Impl() { sodium_memzero(&state, sizeof(state)); }
};

CryptoStreamWriter::CryptoStreamWriter() : impl_(std::make_unique<Impl>()) {}
CryptoStreamWriter::~CryptoStreamWriter() = default;

Result<EncryptionHeader> CryptoStreamWriter::init(const std::string& password, KdfPreset preset) {
    if (password.empty()) {
        return Result<EncryptionHeader>::failure(ErrorCode::BadPassword,
                                                 "Password cannot be empty");
    }
    if (!ensure_sodium_init()) {
        return Result<EncryptionHeader>::failure(ErrorCode::WriteError,
                                                 "Failed initializing libsodium");
    }

    EncryptionHeader hdr;
    hdr.params_id = static_cast<uint32_t>(preset);
    randombytes_buf(hdr.salt.data(), hdr.salt.size());

    SecretKeyGuard key;
    auto k_res = derive_key(password, hdr.salt, hdr.params_id, key);
    if (!k_res.ok()) {
        return Result<EncryptionHeader>::failure(k_res.error());
    }

    if (crypto_secretstream_xchacha20poly1305_init_push(&impl_->state, hdr.stream_header.data(),
                                                        key.bytes.data()) != 0) {
        return Result<EncryptionHeader>::failure(ErrorCode::WriteError,
                                                 "Failed initializing encryption stream");
    }
    impl_->initialized = true;
    return Result<EncryptionHeader>::success(hdr);
}

Result<std::vector<uint8_t>> CryptoStreamWriter::seal_chunk(const std::vector<uint8_t>& plain,
                                                            bool is_final) {
    if (!impl_->initialized) {
        return Result<std::vector<uint8_t>>::failure(ErrorCode::WriteError,
                                                     "Encryption stream not initialized");
    }
    std::vector<uint8_t> cipher(plain.size() + crypto_secretstream_xchacha20poly1305_ABYTES);
    unsigned long long out_len = 0;
    const uint8_t tag = is_final ? crypto_secretstream_xchacha20poly1305_TAG_FINAL : 0;
    if (crypto_secretstream_xchacha20poly1305_push(&impl_->state, cipher.data(), &out_len,
                                                   plain.data(), plain.size(), nullptr, 0,
                                                   tag) != 0) {
        return Result<std::vector<uint8_t>>::failure(ErrorCode::WriteError,
                                                     "Failed encrypting block");
    }
    cipher.resize(static_cast<std::size_t>(out_len));
    return Result<std::vector<uint8_t>>::success(std::move(cipher));
}

struct CryptoStreamReader::Impl {
    crypto_secretstream_xchacha20poly1305_state state{};
    bool initialized = false;
    ~Impl() { sodium_memzero(&state, sizeof(state)); }
};

CryptoStreamReader::CryptoStreamReader() : impl_(std::make_unique<Impl>()) {}
CryptoStreamReader::~CryptoStreamReader() = default;

Result<void> CryptoStreamReader::init(const std::string& password, const EncryptionHeader& header) {
    if (password.empty()) {
        return Result<void>::failure(ErrorCode::BadPassword,
                                     "Password required to decrypt this file",
                                     "Supply the password via --password or the UI field.");
    }
    if (!ensure_sodium_init()) {
        return Result<void>::failure(ErrorCode::WriteError, "Failed initializing libsodium");
    }

    SecretKeyGuard key;
    auto k_res = derive_key(password, header.salt, header.params_id, key);
    if (!k_res.ok()) {
        return Result<void>::failure(k_res.error());
    }

    if (crypto_secretstream_xchacha20poly1305_init_pull(&impl_->state, header.stream_header.data(),
                                                        key.bytes.data()) != 0) {
        return Result<void>::failure(ErrorCode::BadPassword,
                                     "Wrong password or corrupted encryption header");
    }
    impl_->initialized = true;
    return Result<void>::success();
}

Result<std::vector<uint8_t>> CryptoStreamReader::open_chunk(const std::vector<uint8_t>& cipher,
                                                          bool expect_final) {
    if (!impl_->initialized) {
        return Result<std::vector<uint8_t>>::failure(ErrorCode::BadPassword,
                                                     "Decryption stream not initialized");
    }
    if (cipher.size() < crypto_secretstream_xchacha20poly1305_ABYTES) {
        return Result<std::vector<uint8_t>>::failure(ErrorCode::BadPassword,
                                                     "Wrong password or truncated ciphertext");
    }

    std::vector<uint8_t> plain(cipher.size() - crypto_secretstream_xchacha20poly1305_ABYTES);
    unsigned long long out_len = 0;
    unsigned char tag = 0;
    if (crypto_secretstream_xchacha20poly1305_pull(&impl_->state, plain.data(), &out_len, &tag,
                                                   cipher.data(), cipher.size(), nullptr, 0) != 0) {
        return Result<std::vector<uint8_t>>::failure(
            ErrorCode::BadPassword, "Wrong password or tampered ciphertext",
            "Verify your password and ensure the file is intact.");
    }
    plain.resize(static_cast<std::size_t>(out_len));

    const bool is_final = (tag == crypto_secretstream_xchacha20poly1305_TAG_FINAL);
    if (expect_final != is_final) {
        return Result<std::vector<uint8_t>>::failure(
            ErrorCode::BadPassword, "Encrypted stream truncated or reordered");
    }

    return Result<std::vector<uint8_t>>::success(std::move(plain));
}

#else

struct CryptoStreamWriter::Impl {};
CryptoStreamWriter::CryptoStreamWriter() : impl_(std::make_unique<Impl>()) {}
CryptoStreamWriter::~CryptoStreamWriter() = default;
Result<EncryptionHeader> CryptoStreamWriter::init(const std::string&, KdfPreset) {
    return Result<EncryptionHeader>::failure(ErrorCode::UnsupportedType,
                                             "Built without libsodium encryption support");
}
Result<std::vector<uint8_t>> CryptoStreamWriter::seal_chunk(const std::vector<uint8_t>&, bool) {
    return Result<std::vector<uint8_t>>::failure(ErrorCode::UnsupportedType,
                                                 "Built without libsodium encryption support");
}

struct CryptoStreamReader::Impl {};
CryptoStreamReader::CryptoStreamReader() : impl_(std::make_unique<Impl>()) {}
CryptoStreamReader::~CryptoStreamReader() = default;
Result<void> CryptoStreamReader::init(const std::string&, const EncryptionHeader&) {
    return Result<void>::failure(ErrorCode::UnsupportedType,
                                 "Built without libsodium encryption support");
}
Result<std::vector<uint8_t>> CryptoStreamReader::open_chunk(const std::vector<uint8_t>&, bool) {
    return Result<std::vector<uint8_t>>::failure(ErrorCode::UnsupportedType,
                                                 "Built without libsodium encryption support");
}

#endif

}  // namespace nanozip
