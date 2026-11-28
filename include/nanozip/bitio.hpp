#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace nanozip {

class BitWriter {
public:
    BitWriter() = default;

    void write_bit(uint8_t bit);
    void write_bits(uint64_t bits, uint8_t count);
    void flush();

    [[nodiscard]] uint64_t bit_count() const noexcept { return total_bits_; }
    [[nodiscard]] const std::vector<uint8_t>& bytes() const noexcept { return buffer_; }
    [[nodiscard]] std::vector<uint8_t> take_bytes() noexcept { return std::move(buffer_); }

private:
    std::vector<uint8_t> buffer_;
    uint64_t accumulator_ = 0;
    uint8_t pending_bits_ = 0;
    uint64_t total_bits_ = 0;
};

class BitReader {
public:
    BitReader(const uint8_t* data, std::size_t byte_len, uint64_t total_bits) noexcept;
    BitReader(const std::vector<uint8_t>& data, uint64_t total_bits) noexcept;

    [[nodiscard]] uint64_t bits_remaining() const noexcept { return total_bits_ - bit_pos_; }
    [[nodiscard]] uint64_t bit_position() const noexcept { return bit_pos_; }
    [[nodiscard]] bool eof() const noexcept { return bit_pos_ >= total_bits_; }

    [[nodiscard]] uint32_t peek_bits(uint8_t count);
    void consume_bits(uint8_t count);
    [[nodiscard]] bool read_bit(uint8_t& out);

    [[nodiscard]] const uint8_t* data() const noexcept { return data_; }
    [[nodiscard]] std::size_t byte_len() const noexcept { return byte_len_; }
    [[nodiscard]] uint64_t total_bits() const noexcept { return total_bits_; }

private:
    void refill() noexcept;

    const uint8_t* data_ = nullptr;
    std::size_t byte_len_ = 0;
    std::size_t byte_pos_ = 0;
    uint64_t total_bits_ = 0;
    uint64_t bit_pos_ = 0;
    uint64_t bit_buf_ = 0;
    uint8_t bit_buf_len_ = 0;
};

}  // namespace nanozip
