#include "nanozip/sha256.hpp"

#include <cstring>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace nanozip {

namespace {

constexpr uint32_t kRoundConstants[64] = {
    0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U, 0x3956c25bU, 0x59f111f1U, 0x923f82a4U,
    0xab1c5ed5U, 0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U, 0x72be5d74U, 0x80deb1feU,
    0x9bdc06a7U, 0xc19bf174U, 0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU, 0x2de92c6fU,
    0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU, 0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U,
    0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U, 0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU,
    0x53380d13U, 0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U, 0xa2bfe8a1U, 0xa81a664bU,
    0xc24b8b70U, 0xc76c51a3U, 0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U, 0x19a4c116U,
    0x1e376c08U, 0x2748774cU, 0x34b0bcb5U, 0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
    0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U, 0x90befffaU, 0xa4506cebU, 0xbef9a3f7U,
    0xc67178f2U};

constexpr uint32_t rotr(uint32_t x, uint32_t n) noexcept {
    return (x >> n) | (x << (32U - n));
}

}  // namespace

Sha256::Sha256() noexcept {
    state_[0] = 0x6a09e667U;
    state_[1] = 0xbb67ae85U;
    state_[2] = 0x3c6ef372U;
    state_[3] = 0xa54ff53aU;
    state_[4] = 0x510e527fU;
    state_[5] = 0x9b05688cU;
    state_[6] = 0x1f83d9abU;
    state_[7] = 0x5be0cd19U;
}

void Sha256::transform(const uint8_t block[64]) noexcept {
    uint32_t w[64]{};
    for (int i = 0; i < 16; ++i) {
        w[i] = (static_cast<uint32_t>(block[i * 4]) << 24U) |
               (static_cast<uint32_t>(block[i * 4 + 1]) << 16U) |
               (static_cast<uint32_t>(block[i * 4 + 2]) << 8U) |
               static_cast<uint32_t>(block[i * 4 + 3]);
    }
    for (int i = 16; i < 64; ++i) {
        const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3U);
        const uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10U);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    uint32_t a = state_[0];
    uint32_t b = state_[1];
    uint32_t c = state_[2];
    uint32_t d = state_[3];
    uint32_t e = state_[4];
    uint32_t f = state_[5];
    uint32_t g = state_[6];
    uint32_t h = state_[7];

    for (int i = 0; i < 64; ++i) {
        const uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
        const uint32_t ch = (e & f) ^ ((~e) & g);
        const uint32_t temp1 = h + S1 + ch + kRoundConstants[i] + w[i];
        const uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
        const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        const uint32_t temp2 = S0 + maj;

        h = g;
        g = f;
        f = e;
        e = d + temp1;
        d = c;
        c = b;
        b = a;
        a = temp1 + temp2;
    }

    state_[0] += a;
    state_[1] += b;
    state_[2] += c;
    state_[3] += d;
    state_[4] += e;
    state_[5] += f;
    state_[6] += g;
    state_[7] += h;
}

void Sha256::update(const uint8_t* data, std::size_t len) noexcept {
    if (data == nullptr || len == 0) {
        return;
    }
    bit_len_ += static_cast<uint64_t>(len) * 8ULL;
    std::size_t offset = 0;

    if (buffer_len_ > 0) {
        const std::size_t need = 64 - buffer_len_;
        const std::size_t take = (len < need) ? len : need;
        std::memcpy(buffer_ + buffer_len_, data, take);
        buffer_len_ += take;
        offset += take;
        if (buffer_len_ == 64) {
            transform(buffer_);
            buffer_len_ = 0;
        }
    }

    while (offset + 64 <= len) {
        transform(data + offset);
        offset += 64;
    }

    if (offset < len) {
        buffer_len_ = len - offset;
        std::memcpy(buffer_, data + offset, buffer_len_);
    }
}

void Sha256::update(const std::vector<uint8_t>& data) noexcept {
    update(data.data(), data.size());
}

std::array<uint8_t, Sha256::kDigestBytes> Sha256::final() noexcept {
    buffer_[buffer_len_++] = 0x80U;
    if (buffer_len_ > 56) {
        std::memset(buffer_ + buffer_len_, 0, 64 - buffer_len_);
        transform(buffer_);
        buffer_len_ = 0;
    }
    std::memset(buffer_ + buffer_len_, 0, 56 - buffer_len_);
    for (int i = 0; i < 8; ++i) {
        buffer_[56 + i] = static_cast<uint8_t>((bit_len_ >> (56 - i * 8)) & 0xFFULL);
    }
    transform(buffer_);

    std::array<uint8_t, kDigestBytes> digest{};
    for (int i = 0; i < 8; ++i) {
        digest[static_cast<std::size_t>(i * 4)] =
            static_cast<uint8_t>((state_[i] >> 24U) & 0xFFU);
        digest[static_cast<std::size_t>(i * 4 + 1)] =
            static_cast<uint8_t>((state_[i] >> 16U) & 0xFFU);
        digest[static_cast<std::size_t>(i * 4 + 2)] =
            static_cast<uint8_t>((state_[i] >> 8U) & 0xFFU);
        digest[static_cast<std::size_t>(i * 4 + 3)] = static_cast<uint8_t>(state_[i] & 0xFFU);
    }
    return digest;
}

std::string Sha256::hex(const uint8_t* data, std::size_t len) {
    Sha256 ctx;
    ctx.update(data, len);
    const auto d = ctx.final();
    std::ostringstream oss;
    oss << std::hex << std::setfill('0');
    for (uint8_t b : d) {
        oss << std::setw(2) << static_cast<int>(b);
    }
    return oss.str();
}

std::string Sha256::hex(const std::vector<uint8_t>& data) {
    return hex(data.data(), data.size());
}

std::string Sha256::hex_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) {
        return "";
    }
    Sha256 ctx;
    std::array<char, 65536> buf{};
    while (in.good()) {
        in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
        const std::streamsize got = in.gcount();
        if (got > 0) {
            ctx.update(reinterpret_cast<const uint8_t*>(buf.data()),
                       static_cast<std::size_t>(got));
        }
    }
    const auto d = ctx.final();
    std::ostringstream oss;
    oss << std::hex << std::setfill('0');
    for (uint8_t b : d) {
        oss << std::setw(2) << static_cast<int>(b);
    }
    return oss.str();
}

}  // namespace nanozip
