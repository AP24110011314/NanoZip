#include "catch_amalgamated.hpp"
#include "nanozip/container.hpp"
#include "nanozip/crc32.hpp"
#include "nanozip/stats.hpp"

#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>

namespace {

std::vector<uint8_t> read_file_bytes(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary | std::ios::ate);
    REQUIRE(in.is_open());
    const auto sz = in.tellg();
    in.seekg(0, std::ios::beg);
    std::vector<uint8_t> data(static_cast<std::size_t>(sz));
    if (sz > 0) {
        in.read(reinterpret_cast<char*>(data.data()), sz);
    }
    return data;
}

void write_file_bytes(const std::filesystem::path& p, const std::vector<uint8_t>& data) {
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    REQUIRE(out.is_open());
    if (!data.empty()) {
        out.write(reinterpret_cast<const char*>(data.data()),
                  static_cast<std::streamsize>(data.size()));
    }
}

void patch_header_crc(std::vector<uint8_t>& nzip) {
    // Recompute header CRC over bytes [0 .. 28) and store at [28 .. 32)
    REQUIRE(nzip.size() >= 36);
    const uint32_t crc = nanozip::Crc32::compute(nzip.data(), 28);
    nzip[28] = static_cast<uint8_t>(crc & 0xFFU);
    nzip[29] = static_cast<uint8_t>((crc >> 8U) & 0xFFU);
    nzip[30] = static_cast<uint8_t>((crc >> 16U) & 0xFFU);
    nzip[31] = static_cast<uint8_t>((crc >> 24U) & 0xFFU);
}

}  // namespace

TEST_CASE("Crc32 matches standard IEEE 802.3 test vectors", "[crc32]") {
    REQUIRE(nanozip::Crc32::compute(nullptr, 0) == 0x00000000U);
    const std::string msg = "123456789";
    REQUIRE(nanozip::Crc32::compute(reinterpret_cast<const uint8_t*>(msg.data()), msg.size()) ==
            0xCBF43926U);
}

TEST_CASE("Stats match hand calculations for 1000 -> 600 example", "[stats]") {
    nanozip::Stats s;
    s.original_size = 1000;
    s.compressed_size = 600;
    s.finalize_derived();

    REQUIRE(s.space_saved == 400);
    REQUIRE(s.percent_saved == Catch::Approx(40.0));
    REQUIRE(s.ratio == Catch::Approx(1.666667).margin(0.001));
    REQUIRE(s.bits_per_byte == Catch::Approx(4.8));
}

TEST_CASE("Container round-trips core byte patterns and selects optimal blocks", "[container]") {
    SECTION("Empty input produces 36-byte container and restores to 0 bytes") {
        const auto comp = nanozip::Container::compress_bytes({});
        REQUIRE(comp.ok());
        REQUIRE(comp.value().size() == 36);
        REQUIRE(std::memcmp(comp.value().data(), "NZIP", 4) == 0);
        REQUIRE(std::memcmp(comp.value().data() + 32, "NZED", 4) == 0);

        const auto decomp = nanozip::Container::decompress_bytes(comp.value());
        REQUIRE(decomp.ok());
        REQUIRE(decomp.value().empty());
    }

    SECTION("Single repeated symbol 1 MB collapses to SingleSymbol block") {
        const std::vector<uint8_t> raw(1024 * 1024, 0x5A);
        const auto comp = nanozip::Container::compress_bytes(raw);
        REQUIRE(comp.ok());
        // Fixed header (28) + hcrc (4) + block header (9) + symbol (1) + footer (4) = 46 bytes
        REQUIRE(comp.value().size() == 46);

        const auto decomp = nanozip::Container::decompress_bytes(comp.value());
        REQUIRE(decomp.ok());
        REQUIRE(decomp.value() == raw);
    }

    SECTION("Random incompressible data triggers stored-mode fallback") {
        std::mt19937 rng(999);
        std::uniform_int_distribution<int> dist(0, 255);
        std::vector<uint8_t> raw(32768);
        for (auto& b : raw) {
            b = static_cast<uint8_t>(dist(rng));
        }

        const auto comp = nanozip::Container::compress_bytes(raw);
        REQUIRE(comp.ok());
        // Header flags bit 0 must be set (all blocks stored)
        REQUIRE((comp.value()[5] & nanozip::kFlagAllStored) != 0);
        REQUIRE(comp.value().size() == raw.size() + 36 + 9);

        const auto decomp = nanozip::Container::decompress_bytes(comp.value());
        REQUIRE(decomp.ok());
        REQUIRE(decomp.value() == raw);
    }

    SECTION("Skewed Fibonacci input stays <= 15-bit lengths inside container") {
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

        const auto comp = nanozip::Container::compress_bytes(raw);
        REQUIRE(comp.ok());
        const auto decomp = nanozip::Container::decompress_bytes(comp.value());
        REQUIRE(decomp.ok());
        REQUIRE(decomp.value() == raw);
    }

    SECTION("Dense vs sparse table auto-selection works across alphabet sizes") {
        // 80 unique symbols -> dense table (128B); 10 unique symbols -> sparse table
        std::vector<uint8_t> dense_raw;
        for (int r = 0; r < 100; ++r) {
            for (uint8_t s = 0; s < 80; ++s) {
                dense_raw.push_back(s);
            }
        }
        const auto comp_dense = nanozip::Container::compress_bytes(dense_raw);
        REQUIRE(comp_dense.ok());
        REQUIRE(comp_dense.value()[32 + 9] == 0);  // table_mode == 0 (dense)
        const auto dec_dense = nanozip::Container::decompress_bytes(comp_dense.value());
        REQUIRE(dec_dense.ok());
        REQUIRE(dec_dense.value() == dense_raw);

        std::vector<uint8_t> sparse_raw(5000);
        for (std::size_t i = 0; i < sparse_raw.size(); ++i) {
            sparse_raw[i] = static_cast<uint8_t>('A' + (i % 5));
        }
        const auto comp_sparse = nanozip::Container::compress_bytes(sparse_raw);
        REQUIRE(comp_sparse.ok());
        REQUIRE(comp_sparse.value()[32 + 9] == 1);  // table_mode == 1 (sparse)
        const auto dec_sparse = nanozip::Container::decompress_bytes(comp_sparse.value());
        REQUIRE(dec_sparse.ok());
        REQUIRE(dec_sparse.value() == sparse_raw);
    }
}

TEST_CASE("Container file operations, metadata, and error-handling matrix", "[container][errors]") {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "nanozip_phase2_container_test";
    fs::remove_all(dir);
    fs::create_directories(dir);

    // Prepare sample text file
    std::string text;
    for (int i = 0; i < 40; ++i) {
        text += "NanoZip compresses repeated English text reliably with canonical Huffman codes.\n";
    }
    const fs::path src = dir / "notes.txt";
    const fs::path nzip = dir / "notes.nzip";
    const fs::path dst = dir / "notes_restored.txt";
    write_file_bytes(src, std::vector<uint8_t>(text.begin(), text.end()));

    nanozip::CompressOptions copts;
    copts.include_metadata = true;
    copts.filename = "../../evil/path/notes.txt";
    copts.mtime = 1700000000;
    const auto c_res = nanozip::Container::compress_file(src.string(), nzip.string(), copts);
    REQUIRE(c_res.ok());
    REQUIRE(c_res.value().compressed_size < c_res.value().original_size);
    REQUIRE(c_res.value().filename == "notes.txt");

    const auto i_res = nanozip::Container::inspect_file(nzip.string());
    REQUIRE(i_res.ok());
    REQUIRE(i_res.value().original_size == text.size());
    REQUIRE(i_res.value().compressed_size == fs::file_size(nzip));
    REQUIRE(i_res.value().has_metadata);
    REQUIRE(i_res.value().filename == "notes.txt");
    REQUIRE(i_res.value().mtime == 1700000000);

    const auto v_res = nanozip::Container::verify_file(nzip.string());
    REQUIRE(v_res.ok());
    REQUIRE(v_res.value().orig_crc32 == c_res.value().orig_crc32);

    const auto d_res = nanozip::Container::decompress_file(nzip.string(), dst.string());
    REQUIRE(d_res.ok());
    const auto restored = read_file_bytes(dst);
    REQUIRE(std::string(restored.begin(), restored.end()) == text);

    SECTION("Missing input file -> FILE_NOT_FOUND") {
        const auto err = nanozip::Container::compress_file((dir / "missing.txt").string(),
                                                         (dir / "out.nzip").string());
        REQUIRE_FALSE(err.ok());
        REQUIRE(err.error().code == nanozip::ErrorCode::FileNotFound);
    }

    SECTION("Random file given to decompress -> BAD_MAGIC") {
        const fs::path bad = dir / "random.bin";
        write_file_bytes(bad, {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08});
        const auto err = nanozip::Container::decompress_file(bad.string(), dst.string());
        REQUIRE_FALSE(err.ok());
        REQUIRE(err.error().code == nanozip::ErrorCode::BadMagic);
    }

    SECTION("Flipped header byte -> HEADER_CORRUPT") {
        auto mutated = read_file_bytes(nzip);
        mutated[10] ^= 0x01U;  // flip orig_size byte
        const fs::path bad_hdr = dir / "bad_hdr.nzip";
        write_file_bytes(bad_hdr, mutated);
        const auto err = nanozip::Container::decompress_file(bad_hdr.string(), dst.string());
        REQUIRE_FALSE(err.ok());
        REQUIRE(err.error().code == nanozip::ErrorCode::HeaderCorrupt);
    }

    SECTION("Flipped payload byte -> DATA_CORRUPT") {
        auto mutated = read_file_bytes(nzip);
        REQUIRE(mutated.size() > 60);
        mutated[mutated.size() - 8] ^= 0xFFU;  // inside packed payload before footer
        const fs::path bad_data = dir / "bad_data.nzip";
        write_file_bytes(bad_data, mutated);
        const auto err = nanozip::Container::decompress_file(bad_data.string(), dst.string());
        REQUIRE_FALSE(err.ok());
        REQUIRE(err.error().code == nanozip::ErrorCode::DataCorrupt);
    }

    SECTION("Truncated file -> TRUNCATED") {
        auto mutated = read_file_bytes(nzip);
        mutated.resize(mutated.size() / 2);
        const fs::path trunc = dir / "trunc.nzip";
        write_file_bytes(trunc, mutated);
        const auto err = nanozip::Container::decompress_file(trunc.string(), dst.string());
        REQUIRE_FALSE(err.ok());
        REQUIRE(err.error().code == nanozip::ErrorCode::Truncated);
    }

    SECTION("Version = 99 -> UNSUPPORTED_VERSION") {
        auto mutated = read_file_bytes(nzip);
        mutated[4] = 99;
        const fs::path fut = dir / "future.nzip";
        write_file_bytes(fut, mutated);
        const auto err = nanozip::Container::decompress_file(fut.string(), dst.string());
        REQUIRE_FALSE(err.ok());
        REQUIRE(err.error().code == nanozip::ErrorCode::UnsupportedVersion);
    }

    SECTION("Huge declared orig_size -> SIZE_LIMIT without allocating") {
        const auto base = nanozip::Container::compress_bytes({1, 2, 3, 4});
        REQUIRE(base.ok());
        auto bomb = base.value();
        // Set orig_size (offset 8..16) to 1 TB (0x10000000000)
        const uint64_t one_tb = 1024ULL * 1024ULL * 1024ULL * 1024ULL;
        for (int i = 0; i < 8; ++i) {
            bomb[8 + i] = static_cast<uint8_t>((one_tb >> (8 * i)) & 0xFFULL);
        }
        patch_header_crc(bomb);
        const auto err = nanozip::Container::decompress_bytes(bomb);
        REQUIRE_FALSE(err.ok());
        REQUIRE(err.error().code == nanozip::ErrorCode::SizeLimit);
    }

    SECTION("Unwritable output path -> WRITE_ERROR") {
        const fs::path bad_out = dir / "nonexistent_subdir" / "out.txt";
        const auto err = nanozip::Container::decompress_file(nzip.string(), bad_out.string());
        REQUIRE_FALSE(err.ok());
        REQUIRE(err.error().code == nanozip::ErrorCode::WriteError);
    }

    fs::remove_all(dir);
}
