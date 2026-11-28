#include "nanozip/bitio.hpp"

#include <algorithm>
#include <stdexcept>

namespace nanozip {

void BitWriter::write_bit(uint8_t bit) {
    write_bits(bit & 1U, 1);
}

void BitWriter::write_bits(uint64_t bits, uint8_t count) {
    if (count == 0) {
        return;
    }
    if (count > 56) {
        const uint8_t first = static_cast<uint8_t>(count - 32);
        write_bits(bits >> 32, first);
        write_bits(bits & 0xFFFFFFFFULL, 32);
        return;
    }

    const uint64_t mask = (1ULL << count) - 1ULL;
    accumulator_ = (accumulator_ << count) | (bits & mask);
    pending_bits_ = static_cast<uint8_t>(pending_bits_ + count);
    total_bits_ += count;

    while (pending_bits_ >= 8) {
        const uint8_t shift = static_cast<uint8_t>(pending_bits_ - 8);
        buffer_.push_back(static_cast<uint8_t>((accumulator_ >> shift) & 0xFFULL));
        pending_bits_ = shift;
        if (pending_bits_ == 0) {
            accumulator_ = 0;
        } else {
            accumulator_ &= (1ULL << pending_bits_) - 1ULL;
        }
    }
}

void BitWriter::flush() {
    if (pending_bits_ > 0) {
        const uint8_t padded = static_cast<uint8_t>(accumulator_ << (8 - pending_bits_));
        buffer_.push_back(padded);
        accumulator_ = 0;
        pending_bits_ = 0;
    }
}

BitReader::BitReader(const uint8_t* data, std::size_t byte_len, uint64_t total_bits) noexcept
    : data_(data), byte_len_(byte_len), total_bits_(total_bits) {}

BitReader::BitReader(const std::vector<uint8_t>& data, uint64_t total_bits) noexcept
    : data_(data.data()), byte_len_(data.size()), total_bits_(total_bits) {}

void BitReader::refill() noexcept {
    while (bit_buf_len_ <= 56 && byte_pos_ < byte_len_) {
        bit_buf_ = (bit_buf_ << 8) | static_cast<uint64_t>(data_[byte_pos_++]);
        bit_buf_len_ = static_cast<uint8_t>(bit_buf_len_ + 8);
    }
}

uint32_t BitReader::peek_bits(uint8_t count) {
    if (count == 0 || count > 32) {
        throw std::invalid_argument("peek_bits count must be in 1..32");
    }
    refill();

    uint64_t val = 0;
    if (bit_buf_len_ >= count) {
        val = (bit_buf_ >> (bit_buf_len_ - count)) & ((1ULL << count) - 1ULL);
    } else if (bit_buf_len_ > 0) {
        val = (bit_buf_ << (count - bit_buf_len_)) & ((1ULL << count) - 1ULL);
    }

    // Mask out any bits past total_bits_ so trailing padding cannot affect lookup.
    const uint64_t rem = bits_remaining();
    if (rem < count) {
        const uint8_t valid = static_cast<uint8_t>(rem);
        const uint8_t pad = static_cast<uint8_t>(count - valid);
        const uint64_t valid_mask = (valid == 0) ? 0ULL : (((1ULL << valid) - 1ULL) << pad);
        val &= valid_mask;
    }

    return static_cast<uint32_t>(val);
}

void BitReader::consume_bits(uint8_t count) {
    if (count == 0) {
        return;
    }
    if (count > bits_remaining()) {
        throw std::out_of_range("BitReader::consume_bits past end of stream");
    }
    if (bit_buf_len_ < count) {
        refill();
    }
    if (bit_buf_len_ < count) {
        throw std::out_of_range("BitReader::consume_bits past physical buffer");
    }
    bit_buf_len_ = static_cast<uint8_t>(bit_buf_len_ - count);
    if (bit_buf_len_ == 0) {
        bit_buf_ = 0;
    } else {
        bit_buf_ &= (1ULL << bit_buf_len_) - 1ULL;
    }
    bit_pos_ += count;
}

bool BitReader::read_bit(uint8_t& out) {
    if (bits_remaining() == 0) {
        return false;
    }
    refill();
    if (bit_buf_len_ == 0) {
        return false;
    }
    out = static_cast<uint8_t>((bit_buf_ >> (bit_buf_len_ - 1)) & 1ULL);
    consume_bits(1);
    return true;
}

}  // namespace nanozip
