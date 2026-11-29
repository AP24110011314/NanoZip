#include "nanozip/rle.hpp"

#include <algorithm>

namespace nanozip {

std::vector<uint8_t> RleCodec::encode(const uint8_t* data, std::size_t len) {
    std::vector<uint8_t> out;
    if (data == nullptr || len == 0) {
        return out;
    }
    out.reserve(len);

    std::size_t i = 0;
    while (i < len) {
        // Count identical run starting at i (max 130)
        std::size_t run = 1;
        while (i + run < len && run < 130 && data[i + run] == data[i]) {
            ++run;
        }

        if (run >= 3) {
            out.push_back(static_cast<uint8_t>(128U + (run - 3U)));
            out.push_back(data[i]);
            i += run;
            continue;
        }

        // Collect literal bytes until a run >= 3 starts or 128 literals reached
        const std::size_t lit_start = i;
        std::size_t lit_len = 0;
        while (i < len && lit_len < 128) {
            std::size_t look = 1;
            while (i + look < len && look < 3 && data[i + look] == data[i]) {
                ++look;
            }
            if (look >= 3) {
                break;
            }
            ++i;
            ++lit_len;
        }
        out.push_back(static_cast<uint8_t>(lit_len - 1U));
        out.insert(out.end(), data + lit_start, data + lit_start + lit_len);
    }

    return out;
}

std::vector<uint8_t> RleCodec::encode(const std::vector<uint8_t>& data) {
    return encode(data.data(), data.size());
}

Result<std::vector<uint8_t>> RleCodec::decode(const uint8_t* data, std::size_t len,
                                              uint64_t max_output_bytes) {
    std::vector<uint8_t> out;
    if (len == 0) {
        return Result<std::vector<uint8_t>>::success(std::move(out));
    }

    std::size_t i = 0;
    while (i < len) {
        const uint8_t ctrl = data[i++];
        if (ctrl <= 127) {
            const std::size_t count = static_cast<std::size_t>(ctrl) + 1U;
            if (i + count > len) {
                return Result<std::vector<uint8_t>>::failure(
                    ErrorCode::DataCorrupt, "Truncated RLE literal run");
            }
            if (out.size() + count > max_output_bytes) {
                return Result<std::vector<uint8_t>>::failure(
                    ErrorCode::SizeLimit, "RLE decoded size exceeds safety limit");
            }
            out.insert(out.end(), data + i, data + i + count);
            i += count;
        } else {
            const std::size_t count = static_cast<std::size_t>(ctrl - 128U) + 3U;
            if (i >= len) {
                return Result<std::vector<uint8_t>>::failure(
                    ErrorCode::DataCorrupt, "Truncated RLE repeat run");
            }
            if (out.size() + count > max_output_bytes) {
                return Result<std::vector<uint8_t>>::failure(
                    ErrorCode::SizeLimit, "RLE decoded size exceeds safety limit");
            }
            const uint8_t val = data[i++];
            out.insert(out.end(), count, val);
        }
    }

    return Result<std::vector<uint8_t>>::success(std::move(out));
}

Result<std::vector<uint8_t>> RleCodec::decode(const std::vector<uint8_t>& data,
                                              uint64_t max_output_bytes) {
    return decode(data.data(), data.size(), max_output_bytes);
}

}  // namespace nanozip
