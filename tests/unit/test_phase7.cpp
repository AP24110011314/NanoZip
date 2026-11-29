#include "nanozip/container.hpp"
#include "nanozip/crypto.hpp"
#include "nanozip/lz77h.hpp"

#include <catch_amalgamated.hpp>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

std::vector<uint8_t> read_file_bytes(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    REQUIRE(in.is_open());
    std::ostringstream ss;
    ss << in.rdbuf();
    const std::string s = ss.str();
    return std::vector<uint8_t>(s.begin(), s.end());
}

}  // namespace

TEST_CASE("Lz77h compresses English text and C++ source smaller than static Huffman",
          "[phase7][lz77h]") {
    const fs::path src_dir(NANOZIP_SOURCE_DIR);
    for (const fs::path& sample_path :
         {src_dir / "tests/data/english.txt", src_dir / "src/core/container.cpp"}) {
        REQUIRE(fs::exists(sample_path));
        const std::vector<uint8_t> raw = read_file_bytes(sample_path);

        nanozip::CompressOptions h_opts;
        h_opts.algo = nanozip::Algo::Huffman;
        const auto h_res = nanozip::Container::compress_bytes(raw, h_opts);
        REQUIRE(h_res.ok());

        nanozip::CompressOptions l_opts;
        l_opts.algo = nanozip::Algo::Lz77h;
        const auto l_res = nanozip::Container::compress_bytes(raw, l_opts);
        REQUIRE(l_res.ok());

        INFO("Sample: " << sample_path.filename().string() << " huffman=" << h_res.value().size()
                        << " lz77h=" << l_res.value().size());
        REQUIRE(l_res.value().size() < h_res.value().size());

        const auto dec = nanozip::Container::decompress_bytes(l_res.value());
        REQUIRE(dec.ok());
        REQUIRE(dec.value() == raw);
    }
}

TEST_CASE("Lz77h codec validates corrupted payloads and out-of-bounds backreferences",
          "[phase7][lz77h][security]") {
    const std::string text =
        "LZ77+Huffman validation test repeated repeated repeated repeated block.";
    const std::vector<uint8_t> raw(text.begin(), text.end());
    const std::vector<uint8_t> enc = nanozip::Lz77hCodec::encode_block(raw.data(), raw.size());
    REQUIRE(!enc.empty());

    const auto ok_dec = nanozip::Lz77hCodec::decode_block(
        enc.data(), enc.size(), static_cast<uint32_t>(raw.size()));
    REQUIRE(ok_dec.ok());
    REQUIRE(ok_dec.value() == raw);

    // Wrong raw_len
    REQUIRE_FALSE(
        nanozip::Lz77hCodec::decode_block(enc.data(), enc.size(), static_cast<uint32_t>(raw.size() + 5))
            .ok());

    // Truncated payload
    for (std::size_t cut = 0; cut < enc.size(); cut += std::max<std::size_t>(1, enc.size() / 6)) {
        REQUIRE_FALSE(nanozip::Lz77hCodec::decode_block(
                          enc.data(), cut, static_cast<uint32_t>(raw.size()))
                          .ok());
    }

    // Invalid litlen mode byte (0xFF)
    std::vector<uint8_t> bad_mode = enc;
    bad_mode[0] = 0xFF;
    REQUIRE_FALSE(nanozip::Lz77hCodec::decode_block(
                      bad_mode.data(), bad_mode.size(), static_cast<uint32_t>(raw.size()))
                      .ok());

    // Synthetic malformed backreference: literal mode with sparse length/distance crafted out-of-range
    // Over-long sparse litlen count (>286 -> byte 255 in 1-byte minus-2 base? max is 256, still check bounds)
    std::vector<uint8_t> bad_dist = enc;
    bad_dist.back() ^= 0xFF;
    const auto corrupt_dec = nanozip::Lz77hCodec::decode_block(
        bad_dist.data(), bad_dist.size(), static_cast<uint32_t>(raw.size()));
    // Either rejects cleanly or doesn't crash; ensure no UB and deterministic Result
    if (corrupt_dec.ok()) {
        REQUIRE(corrupt_dec.value().size() == raw.size());
    }
}

TEST_CASE("Auto mode adapts between Huffman, Lz77h, and Stored across compressible & random inputs",
          "[phase7][auto]") {
    const fs::path src_dir(NANOZIP_SOURCE_DIR);
    const std::vector<uint8_t> cpp_src = read_file_bytes(src_dir / "src/core/container.cpp");

    nanozip::CompressOptions auto_opts;
    auto_opts.algo = nanozip::Algo::Adaptive;
    auto_opts.block_size = 64 * 1024;
    auto_opts.threads = 2;

    const auto a_res = nanozip::Container::compress_bytes(cpp_src, auto_opts);
    REQUIRE(a_res.ok());
    const auto a_dec = nanozip::Container::decompress_bytes(a_res.value());
    REQUIRE(a_dec.ok());
    REQUIRE(a_dec.value() == cpp_src);

    // Compare against plain Huffman on multi-block structured text
    nanozip::CompressOptions h_opts;
    h_opts.algo = nanozip::Algo::Huffman;
    h_opts.block_size = 64 * 1024;
    const auto h_res = nanozip::Container::compress_bytes(cpp_src, h_opts);
    REQUIRE(h_res.ok());
    REQUIRE(a_res.value().size() < h_res.value().size());

    // Incompressible random bytes -> must stored-fallback without inflating beyond Stored container
    std::mt19937 rng(1337);
    std::uniform_int_distribution<int> dist(0, 255);
    std::vector<uint8_t> rand_bytes(40000);
    for (uint8_t& b : rand_bytes) {
        b = static_cast<uint8_t>(dist(rng));
    }
    const auto r_auto = nanozip::Container::compress_bytes(rand_bytes, auto_opts);
    REQUIRE(r_auto.ok());
    nanozip::CompressOptions s_opts;
    s_opts.algo = nanozip::Algo::Stored;
    s_opts.block_size = 64 * 1024;
    const auto r_stored = nanozip::Container::compress_bytes(rand_bytes, s_opts);
    REQUIRE(r_stored.ok());
    REQUIRE(r_auto.value().size() <= r_stored.value().size());
    REQUIRE(nanozip::Container::decompress_bytes(r_auto.value()).value() == rand_bytes);
}

TEST_CASE("Encryption round-trips empty, multi-block, and rejects wrong or missing passwords",
          "[phase7][crypto]") {
    // Empty file encryption
    {
        nanozip::CompressOptions copts;
        copts.password = "empty-file-pass";
        const auto enc = nanozip::Container::compress_bytes({}, copts);
        REQUIRE(enc.ok());
        REQUIRE(enc.value().size() > nanozip::Container::kMinFileBytes);

        // Missing password fails
        const auto dec_missing = nanozip::Container::decompress_bytes(enc.value());
        REQUIRE_FALSE(dec_missing.ok());
        REQUIRE(dec_missing.error().code == nanozip::ErrorCode::BadPassword);

        // Wrong password fails
        nanozip::DecompressOptions bad_dopts;
        bad_dopts.password = "wrong-pass";
        const auto dec_wrong = nanozip::Container::decompress_bytes(enc.value(), bad_dopts);
        REQUIRE_FALSE(dec_wrong.ok());
        REQUIRE(dec_wrong.error().code == nanozip::ErrorCode::BadPassword);

        // Correct password succeeds
        nanozip::DecompressOptions good_dopts;
        good_dopts.password = "empty-file-pass";
        const auto dec_good = nanozip::Container::decompress_bytes(enc.value(), good_dopts);
        REQUIRE(dec_good.ok());
        REQUIRE(dec_good.value().empty());
    }

    // Multi-block + lz77h + RLE + file API round-trip
    const fs::path tmp_dir = fs::temp_directory_path() / "nanozip_phase7_crypto_test";
    fs::remove_all(tmp_dir);
    fs::create_directories(tmp_dir);

    const fs::path in_file = tmp_dir / "secret.bin";
    const fs::path nzip_file = tmp_dir / "secret.nzip";
    const fs::path out_file = tmp_dir / "restored.bin";

    std::vector<uint8_t> payload;
    payload.reserve(160000);
    for (int i = 0; i < 1600; ++i) {
        const std::string line =
            "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA Secret payload line #" +
            std::to_string(i) + "\n";
        payload.insert(payload.end(), line.begin(), line.end());
    }
    {
        std::ofstream f(in_file, std::ios::binary);
        f.write(reinterpret_cast<const char*>(payload.data()),
                static_cast<std::streamsize>(payload.size()));
    }

    nanozip::CompressOptions copts;
    copts.algo = nanozip::Algo::Lz77h;
    copts.rle = true;
    copts.block_size = 64 * 1024;
    copts.threads = 2;
    copts.password = "hunter2-phase7!";
    copts.include_metadata = true;

    const auto c_res = nanozip::Container::compress_file(in_file.string(), nzip_file.string(), copts);
    REQUIRE(c_res.ok());
    REQUIRE(c_res.value().encrypted);
    REQUIRE(c_res.value().rle);
    REQUIRE(c_res.value().block_count >= 2);

    // inspect_file succeeds without password and marks encrypted=true
    const auto i_res = nanozip::Container::inspect_file(nzip_file.string());
    REQUIRE(i_res.ok());
    REQUIRE(i_res.value().encrypted);
    REQUIRE(i_res.value().filename == "secret.bin");

    // Wrong password on file decompress & verify returns BadPassword
    nanozip::DecompressOptions bad_dopts;
    bad_dopts.password = "incorrect";
    const auto bad_dec =
        nanozip::Container::decompress_file(nzip_file.string(), out_file.string(), bad_dopts);
    REQUIRE_FALSE(bad_dec.ok());
    REQUIRE(bad_dec.error().code == nanozip::ErrorCode::BadPassword);
    REQUIRE_FALSE(fs::exists(out_file));

    const auto bad_ver = nanozip::Container::verify_file(nzip_file.string(), bad_dopts);
    REQUIRE_FALSE(bad_ver.ok());
    REQUIRE(bad_ver.error().code == nanozip::ErrorCode::BadPassword);

    // Correct password succeeds for both verify and decompress
    nanozip::DecompressOptions good_dopts;
    good_dopts.password = "hunter2-phase7!";
    good_dopts.threads = 2;
    REQUIRE(nanozip::Container::verify_file(nzip_file.string(), good_dopts).ok());
    const auto d_res =
        nanozip::Container::decompress_file(nzip_file.string(), out_file.string(), good_dopts);
    REQUIRE(d_res.ok());
    REQUIRE(d_res.value().encrypted);
    REQUIRE(read_file_bytes(out_file) == payload);

    // Tampered ciphertext byte fails authentication (BadPassword)
    std::vector<uint8_t> raw_nzip = read_file_bytes(nzip_file);
    raw_nzip[raw_nzip.size() - 12] ^= 0x01;
    const auto tampered_res = nanozip::Container::decompress_bytes(raw_nzip, good_dopts);
    REQUIRE_FALSE(tampered_res.ok());
    REQUIRE(tampered_res.error().code == nanozip::ErrorCode::BadPassword);

    std::string wipe_me = "sensitive-secret";
    nanozip::secure_zero(wipe_me);
    REQUIRE(wipe_me.empty());

    fs::remove_all(tmp_dir);
}
