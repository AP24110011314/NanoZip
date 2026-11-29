#include "catch_amalgamated.hpp"
#include "nanozip/bitio.hpp"
#include "nanozip/canonical.hpp"
#include "nanozip/huffman.hpp"
#include "nanozip/nanozip.hpp"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <random>
#include <string>
#include <vector>

namespace {

// Reference tree-walk decoder (test-only) that builds a canonical trie from lengths
// and decodes one bit at a time to cross-check DecodeTable.
std::vector<uint8_t> reference_tree_decode(const nanozip::EncodedBuffer& enc) {
    if (enc.orig_size == 0) {
        return {};
    }

    auto codes_res = nanozip::CanonicalCoder::build_codes(enc.lengths);
    REQUIRE(codes_res.ok());
    const auto& codes = codes_res.value();

    int unique_count = 0;
    uint8_t only_sym = 0;
    for (uint16_t s = 0; s < 256; ++s) {
        if (enc.lengths[s] > 0) {
            ++unique_count;
            only_sym = static_cast<uint8_t>(s);
        }
    }

    if (unique_count == 1) {
        nanozip::BitReader reader(enc.packed, enc.bit_count);
        std::vector<uint8_t> out;
        out.reserve(enc.orig_size);
        for (uint64_t i = 0; i < enc.orig_size; ++i) {
            uint8_t bit = 1;
            REQUIRE(reader.read_bit(bit));
            REQUIRE(bit == 0);
            out.push_back(only_sym);
        }
        REQUIRE(reader.eof());
        return out;
    }

    struct TrieNode {
        int16_t symbol = -1;
        std::unique_ptr<TrieNode> zero;
        std::unique_ptr<TrieNode> one;
    };

    auto root = std::make_unique<TrieNode>();
    for (uint16_t s = 0; s < 256; ++s) {
        const auto& c = codes[s];
        if (c.length == 0) {
            continue;
        }
        TrieNode* cur = root.get();
        for (int shift = static_cast<int>(c.length) - 1; shift >= 0; --shift) {
            const uint8_t bit = static_cast<uint8_t>((c.code >> shift) & 1ULL);
            if (bit == 0) {
                if (!cur->zero) {
                    cur->zero = std::make_unique<TrieNode>();
                }
                cur = cur->zero.get();
            } else {
                if (!cur->one) {
                    cur->one = std::make_unique<TrieNode>();
                }
                cur = cur->one.get();
            }
        }
        cur->symbol = static_cast<int16_t>(s);
    }

    nanozip::BitReader reader(enc.packed, enc.bit_count);
    std::vector<uint8_t> out;
    out.reserve(enc.orig_size);
    for (uint64_t i = 0; i < enc.orig_size; ++i) {
        const TrieNode* cur = root.get();
        while (cur->symbol < 0) {
            uint8_t bit = 0;
            REQUIRE(reader.read_bit(bit));
            cur = (bit == 0) ? cur->zero.get() : cur->one.get();
            REQUIRE(cur != nullptr);
        }
        out.push_back(static_cast<uint8_t>(cur->symbol));
    }
    REQUIRE(reader.eof());
    return out;
}

}  // namespace

TEST_CASE("Brief worked example AAAAABBBBCCCDDE matches specification", "[huffman]") {
    const std::string input = "AAAAABBBBCCCDDE";
    const std::vector<uint8_t> raw(input.begin(), input.end());

    const auto freq = nanozip::Analyzer::analyze(raw);
    const auto tree = nanozip::HuffmanBuilder::build(freq);

    REQUIRE(tree.lengths[static_cast<uint8_t>('A')] == 2);
    REQUIRE(tree.lengths[static_cast<uint8_t>('B')] == 2);
    REQUIRE(tree.lengths[static_cast<uint8_t>('C')] == 2);
    REQUIRE(tree.lengths[static_cast<uint8_t>('D')] == 3);
    REQUIRE(tree.lengths[static_cast<uint8_t>('E')] == 3);
    REQUIRE(tree.steps.size() == 4);
    REQUIRE(nanozip::CanonicalCoder::is_valid_kraft(tree.lengths));

    auto codes_res = nanozip::CanonicalCoder::build_codes(tree.lengths);
    REQUIRE(codes_res.ok());
    const auto& codes = codes_res.value();
    REQUIRE(codes[static_cast<uint8_t>('A')].code == 0b00);
    REQUIRE(codes[static_cast<uint8_t>('B')].code == 0b01);
    REQUIRE(codes[static_cast<uint8_t>('C')].code == 0b10);
    REQUIRE(codes[static_cast<uint8_t>('D')].code == 0b110);
    REQUIRE(codes[static_cast<uint8_t>('E')].code == 0b111);

    const auto enc1 = nanozip::encode_buffer(raw);
    const auto enc2 = nanozip::encode_buffer(raw);
    REQUIRE(enc1.bit_count == 33);
    REQUIRE(enc1.packed.size() == 5);
    REQUIRE(enc1.lengths == enc2.lengths);
    REQUIRE(enc1.packed == enc2.packed);

    const auto dec = nanozip::decode_buffer(enc1);
    REQUIRE(dec.ok());
    REQUIRE(dec.value() == raw);
    REQUIRE(reference_tree_decode(enc1) == raw);
}

TEST_CASE("Kraft equality validation catches invalid tables", "[huffman]") {
    nanozip::CodeLengths valid{};
    valid[65] = 1;
    valid[66] = 2;
    valid[67] = 2;
    REQUIRE(nanozip::CanonicalCoder::is_valid_kraft(valid));

    nanozip::CodeLengths incomplete = valid;
    incomplete[67] = 3;  // 1/2 + 1/4 + 1/8 = 7/8 < 1
    REQUIRE_FALSE(nanozip::CanonicalCoder::is_valid_kraft(incomplete));
    REQUIRE_FALSE(nanozip::DecodeTable::build(incomplete).ok());

    nanozip::CodeLengths oversubscribed = valid;
    oversubscribed[67] = 1;  // 1/2 + 1/4 + 1/2 = 5/4 > 1
    REQUIRE_FALSE(nanozip::CanonicalCoder::is_valid_kraft(oversubscribed));
    REQUIRE_FALSE(nanozip::DecodeTable::build(oversubscribed).ok());

    nanozip::CodeLengths single{};
    single[65] = 1;
    REQUIRE_FALSE(nanozip::CanonicalCoder::is_valid_kraft(single));
}

TEST_CASE("Edge cases round-trip identically", "[huffman]") {
    SECTION("Empty buffer") {
        const std::vector<uint8_t> raw;
        const auto enc = nanozip::encode_buffer(raw);
        REQUIRE(enc.orig_size == 0);
        REQUIRE(enc.bit_count == 0);
        REQUIRE(enc.packed.empty());
        const auto dec = nanozip::decode_buffer(enc);
        REQUIRE(dec.ok());
        REQUIRE(dec.value().empty());
    }

    SECTION("Single byte") {
        const std::vector<uint8_t> raw{0x42};
        const auto enc = nanozip::encode_buffer(raw);
        const auto dec = nanozip::decode_buffer(enc);
        REQUIRE(dec.ok());
        REQUIRE(dec.value() == raw);
        REQUIRE(reference_tree_decode(enc) == raw);
    }

    SECTION("Single repeated symbol") {
        const std::vector<uint8_t> raw(10000, static_cast<uint8_t>('Z'));
        const auto enc = nanozip::encode_buffer(raw);
        REQUIRE(enc.bit_count == 10000);
        const auto dec = nanozip::decode_buffer(enc);
        REQUIRE(dec.ok());
        REQUIRE(dec.value() == raw);
        REQUIRE(reference_tree_decode(enc) == raw);
    }

    SECTION("Two symbols") {
        std::vector<uint8_t> raw(512);
        for (std::size_t i = 0; i < raw.size(); ++i) {
            raw[i] = (i % 3 == 0) ? 0x00 : 0xFF;
        }
        const auto enc = nanozip::encode_buffer(raw);
        REQUIRE(nanozip::CanonicalCoder::is_valid_kraft(enc.lengths));
        const auto dec = nanozip::decode_buffer(enc);
        REQUIRE(dec.ok());
        REQUIRE(dec.value() == raw);
        REQUIRE(reference_tree_decode(enc) == raw);
    }

    SECTION("All 256 byte values") {
        std::vector<uint8_t> raw;
        for (int r = 0; r < 16; ++r) {
            for (int b = 0; b < 256; ++b) {
                raw.push_back(static_cast<uint8_t>(b));
            }
        }
        const auto enc = nanozip::encode_buffer(raw);
        REQUIRE(nanozip::CanonicalCoder::is_valid_kraft(enc.lengths));
        const auto dec = nanozip::decode_buffer(enc);
        REQUIRE(dec.ok());
        REQUIRE(dec.value() == raw);
        REQUIRE(reference_tree_decode(enc) == raw);
    }

    SECTION("Skewed Fibonacci frequencies trigger canonical walk fallback (>15 bits)") {
        // 20 symbols with Fibonacci counts produces code length 19 (>15)
        std::vector<uint8_t> raw;
        uint64_t a = 1;
        uint64_t b = 1;
        for (uint8_t sym = 0; sym < 20; ++sym) {
            for (uint64_t k = 0; k < a; ++k) {
                raw.push_back(sym);
            }
            const uint64_t next = a + b;
            a = b;
            b = next;
        }
        const auto enc = nanozip::encode_buffer(raw);
        REQUIRE(nanozip::CanonicalCoder::is_valid_kraft(enc.lengths));
        auto dt = nanozip::DecodeTable::build(enc.lengths);
        REQUIRE(dt.ok());
        REQUIRE(dt.value().max_length() > 15);
        REQUIRE_FALSE(dt.value().uses_fast_lookup());

        const auto dec = nanozip::decode_buffer(enc);
        REQUIRE(dec.ok());
        REQUIRE(dec.value() == raw);
        REQUIRE(reference_tree_decode(enc) == raw);
    }
}

TEST_CASE("1 MB random buffer and English text round-trip", "[huffman]") {
    SECTION("1 MB random buffer") {
        std::mt19937 rng(12345);
        std::uniform_int_distribution<int> dist(0, 255);
        std::vector<uint8_t> raw(1024 * 1024);
        for (auto& byte : raw) {
            byte = static_cast<uint8_t>(dist(rng));
        }
        const auto enc = nanozip::encode_buffer(raw);
        const auto dec = nanozip::decode_buffer(enc);
        REQUIRE(dec.ok());
        REQUIRE(dec.value() == raw);
    }

    SECTION("English text compresses and round-trips") {
        const std::string para =
            "Huffman coding is a classic lossless data compression algorithm invented in 1952. "
            "Frequent bytes receive short bit codes while rare bytes receive longer bit codes, "
            "and no code is a prefix of another. ";
        std::vector<uint8_t> raw;
        for (int i = 0; i < 64; ++i) {
            raw.insert(raw.end(), para.begin(), para.end());
        }
        const auto enc = nanozip::encode_buffer(raw);
        REQUIRE(enc.packed.size() < raw.size());
        const auto dec = nanozip::decode_buffer(enc);
        REQUIRE(dec.ok());
        REQUIRE(dec.value() == raw);
        REQUIRE(reference_tree_decode(enc) == raw);
    }
}

TEST_CASE("Property test: 1000 random buffers round-trip identically", "[huffman][property]") {
    std::mt19937 rng(20261129);
    for (int trial = 0; trial < 1000; ++trial) {
        const std::size_t len = static_cast<std::size_t>(trial == 0 ? 0 : (rng() % 2048));
        const int max_sym = static_cast<int>(1 + (rng() % 255));
        std::vector<uint8_t> raw(len);
        for (std::size_t i = 0; i < len; ++i) {
            // Mix uniform and skewed selections
            const int r = static_cast<int>(rng() % (max_sym + 1));
            const int r2 = static_cast<int>(rng() % (max_sym + 1));
            raw[i] = static_cast<uint8_t>((trial % 2 == 0) ? r : std::min(r, r2));
        }

        const auto enc = nanozip::encode_buffer(raw);

        int non_zero = 0;
        for (uint8_t l : enc.lengths) {
            if (l > 0) {
                ++non_zero;
            }
        }
        if (non_zero >= 2) {
            REQUIRE(nanozip::CanonicalCoder::is_valid_kraft(enc.lengths));
        }

        const auto dec = nanozip::decode_buffer(enc);
        REQUIRE(dec.ok());
        REQUIRE(dec.value() == raw);

        if (trial < 100) {
            REQUIRE(reference_tree_decode(enc) == raw);
        }
    }
}

TEST_CASE("Phase 1 temporary binary file round-trip", "[huffman][io]") {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "nanozip_phase1_test";
    fs::create_directories(dir);

    const fs::path in_path = dir / "sample.bin";
    const fs::path nz_path = dir / "sample.nzp0";
    const fs::path out_path = dir / "restored.bin";

    std::vector<uint8_t> raw;
    for (int i = 0; i < 500; ++i) {
        const std::string s = "NanoZip binary file test line " + std::to_string(i) + "\n";
        raw.insert(raw.end(), s.begin(), s.end());
    }
    {
        std::ofstream f(in_path, std::ios::binary | std::ios::trunc);
        REQUIRE(f.is_open());
        f.write(reinterpret_cast<const char*>(raw.data()), static_cast<std::streamsize>(raw.size()));
    }

    const auto c_res = nanozip::compress_file_v0(in_path.string(), nz_path.string());
    REQUIRE(c_res.ok());
    const auto d_res = nanozip::decompress_file_v0(nz_path.string(), out_path.string());
    REQUIRE(d_res.ok());

    std::ifstream rf(out_path, std::ios::binary | std::ios::ate);
    REQUIRE(rf.is_open());
    const auto rsize = rf.tellg();
    rf.seekg(0, std::ios::beg);
    std::vector<uint8_t> restored(static_cast<std::size_t>(rsize));
    rf.read(reinterpret_cast<char*>(restored.data()), rsize);
    REQUIRE(restored == raw);

    fs::remove_all(dir);
}
