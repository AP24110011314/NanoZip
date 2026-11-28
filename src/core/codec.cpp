#include "nanozip/bitio.hpp"
#include "nanozip/canonical.hpp"
#include "nanozip/nanozip.hpp"

#include <cstring>
#include <fstream>
#include <limits>

namespace nanozip {

namespace {

constexpr uint8_t kTempMagic[4] = {'N', 'Z', 'P', '0'};

void write_u64_le(std::ostream& out, uint64_t v) {
    uint8_t buf[8];
    for (int i = 0; i < 8; ++i) {
        buf[i] = static_cast<uint8_t>((v >> (8 * i)) & 0xFFULL);
    }
    out.write(reinterpret_cast<const char*>(buf), 8);
}

bool read_u64_le(std::istream& in, uint64_t& v) {
    uint8_t buf[8];
    if (!in.read(reinterpret_cast<char*>(buf), 8)) {
        return false;
    }
    v = 0;
    for (int i = 0; i < 8; ++i) {
        v |= static_cast<uint64_t>(buf[i]) << (8 * i);
    }
    return true;
}

}  // namespace

EncodedBuffer encode_buffer(const uint8_t* data, std::size_t size) {
    EncodedBuffer out;
    out.orig_size = static_cast<uint64_t>(size);
    if (data == nullptr || size == 0) {
        return out;
    }

    const Frequencies freq = Analyzer::analyze(data, size);
    const HuffmanTreeResult tree = HuffmanBuilder::build(freq);
    out.lengths = tree.lengths;

    auto codes_res = CanonicalCoder::build_codes(out.lengths);
    if (!codes_res.ok()) {
        return out;
    }
    const CodeTable& codes = codes_res.value();

    BitWriter writer;
    for (std::size_t i = 0; i < size; ++i) {
        const CanonicalCode& c = codes[data[i]];
        writer.write_bits(c.code, c.length);
    }
    writer.flush();

    out.bit_count = writer.bit_count();
    out.packed = writer.take_bytes();
    return out;
}

EncodedBuffer encode_buffer(const std::vector<uint8_t>& data) {
    return encode_buffer(data.data(), data.size());
}

Result<std::vector<uint8_t>> decode_buffer(const EncodedBuffer& encoded) {
    if (encoded.orig_size > std::numeric_limits<std::size_t>::max()) {
        return Result<std::vector<uint8_t>>::failure(ErrorCode::SizeLimit,
                                                     "Original size exceeds addressable memory");
    }

    const uint64_t min_bytes = (encoded.bit_count + 7ULL) / 8ULL;
    if (encoded.packed.size() < min_bytes) {
        return Result<std::vector<uint8_t>>::failure(ErrorCode::Truncated,
                                                     "Packed buffer smaller than declared bit count");
    }

    auto dt_res = DecodeTable::build(encoded.lengths);
    if (!dt_res.ok()) {
        return Result<std::vector<uint8_t>>::failure(dt_res.error());
    }

    BitReader reader(encoded.packed, encoded.bit_count);
    return dt_res.value().decode(reader, encoded.orig_size);
}

Result<void> compress_file_v0(const std::string& input_path, const std::string& output_path) {
    std::ifstream in(input_path, std::ios::binary | std::ios::ate);
    if (!in.is_open()) {
        return Result<void>::failure(ErrorCode::FileNotFound,
                                     "Cannot open input file: " + input_path);
    }

    const std::streamoff file_size = in.tellg();
    if (file_size < 0) {
        return Result<void>::failure(ErrorCode::ReadError, "Cannot determine input file size");
    }
    in.seekg(0, std::ios::beg);

    std::vector<uint8_t> raw(static_cast<std::size_t>(file_size));
    if (file_size > 0 && !in.read(reinterpret_cast<char*>(raw.data()), file_size)) {
        return Result<void>::failure(ErrorCode::ReadError, "Failed reading input file");
    }

    const EncodedBuffer encoded = encode_buffer(raw);

    std::ofstream out(output_path, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        return Result<void>::failure(ErrorCode::WriteError,
                                     "Cannot open output file: " + output_path);
    }

    out.write(reinterpret_cast<const char*>(kTempMagic), 4);
    write_u64_le(out, encoded.orig_size);
    write_u64_le(out, encoded.bit_count);
    out.write(reinterpret_cast<const char*>(encoded.lengths.data()),
              static_cast<std::streamsize>(encoded.lengths.size()));
    if (!encoded.packed.empty()) {
        out.write(reinterpret_cast<const char*>(encoded.packed.data()),
                  static_cast<std::streamsize>(encoded.packed.size()));
    }
    out.flush();
    if (!out.good()) {
        return Result<void>::failure(ErrorCode::WriteError, "Failed writing output file");
    }
    return Result<void>::success();
}

Result<void> decompress_file_v0(const std::string& input_path, const std::string& output_path) {
    std::ifstream in(input_path, std::ios::binary);
    if (!in.is_open()) {
        return Result<void>::failure(ErrorCode::FileNotFound,
                                     "Cannot open input file: " + input_path);
    }

    uint8_t magic[4]{};
    if (!in.read(reinterpret_cast<char*>(magic), 4)) {
        return Result<void>::failure(ErrorCode::Truncated, "File too small");
    }
    if (std::memcmp(magic, kTempMagic, 4) != 0) {
        return Result<void>::failure(ErrorCode::BadMagic, "Not a Phase 1 temp NanoZip file");
    }

    EncodedBuffer encoded;
    if (!read_u64_le(in, encoded.orig_size) || !read_u64_le(in, encoded.bit_count)) {
        return Result<void>::failure(ErrorCode::Truncated, "Truncated header");
    }
    if (!in.read(reinterpret_cast<char*>(encoded.lengths.data()),
                 static_cast<std::streamsize>(encoded.lengths.size()))) {
        return Result<void>::failure(ErrorCode::Truncated, "Truncated code lengths");
    }

    const uint64_t expected_packed_bytes = (encoded.bit_count + 7ULL) / 8ULL;
    if (expected_packed_bytes > 512ULL * 1024ULL * 1024ULL) {
        return Result<void>::failure(ErrorCode::SizeLimit, "Declared packed size exceeds limit");
    }

    encoded.packed.resize(static_cast<std::size_t>(expected_packed_bytes));
    if (expected_packed_bytes > 0 &&
        !in.read(reinterpret_cast<char*>(encoded.packed.data()),
                 static_cast<std::streamsize>(expected_packed_bytes))) {
        return Result<void>::failure(ErrorCode::Truncated, "Truncated payload");
    }

    auto decoded_res = decode_buffer(encoded);
    if (!decoded_res.ok()) {
        return Result<void>::failure(decoded_res.error());
    }
    const auto& decoded = decoded_res.value();

    std::ofstream out(output_path, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        return Result<void>::failure(ErrorCode::WriteError,
                                     "Cannot open output file: " + output_path);
    }
    if (!decoded.empty()) {
        out.write(reinterpret_cast<const char*>(decoded.data()),
                  static_cast<std::streamsize>(decoded.size()));
    }
    out.flush();
    if (!out.good()) {
        return Result<void>::failure(ErrorCode::WriteError, "Failed writing output file");
    }
    return Result<void>::success();
}

}  // namespace nanozip
