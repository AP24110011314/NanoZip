#include "catch_amalgamated.hpp"
#include "nanozip/canonical.hpp"
#include "nanozip/container.hpp"
#include "nanozip/huffman.hpp"

#include <atomic>
#include <filesystem>
#include <fstream>
#include <vector>

namespace {

std::vector<uint8_t> read_all(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary | std::ios::ate);
    REQUIRE(in.is_open());
    const auto sz = in.tellg();
    in.seekg(0, std::ios::beg);
    std::vector<uint8_t> buf(static_cast<std::size_t>(sz));
    if (sz > 0) {
        in.read(reinterpret_cast<char*>(buf.data()), sz);
    }
    return buf;
}

}  // namespace

TEST_CASE("Parallel compression produces byte-identical output across 1, 2, 4, 8 threads",
          "[scalability][threads]") {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "nanozip_phase3_threads_test";
    fs::remove_all(dir);
    fs::create_directories(dir);

    // 1.2 MB mixed skewed text + binary across multiple blocks (64 KiB block size -> ~19 blocks)
    const fs::path src = dir / "multi_block.bin";
    std::vector<uint8_t> raw;
    raw.reserve(1200 * 1024);
    for (int b = 0; b < 19; ++b) {
        for (int i = 0; i < 64 * 1024; ++i) {
            if (b % 3 == 0) {
                raw.push_back(static_cast<uint8_t>('a' + (i % 7)));
            } else if (b % 3 == 1) {
                raw.push_back(static_cast<uint8_t>((i * 31 + b) & 0x7F));
            } else {
                raw.push_back(0x41);  // Single-symbol block mixed in!
            }
        }
    }
    {
        std::ofstream out(src, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(raw.data()),
                  static_cast<std::streamsize>(raw.size()));
    }

    std::vector<uint8_t> baseline_nzip;
    for (uint32_t t : {1U, 2U, 4U, 8U}) {
        const fs::path nzip_path = dir / ("out_t" + std::to_string(t) + ".nzip");
        const fs::path rest_path = dir / ("rest_t" + std::to_string(t) + ".bin");

        nanozip::CompressOptions copts;
        copts.block_size = 64 * 1024;
        copts.threads = t;
        const auto c_res =
            nanozip::Container::compress_file(src.string(), nzip_path.string(), copts);
        REQUIRE(c_res.ok());
        REQUIRE(c_res.value().block_count == 19);

        const auto cur_nzip = read_all(nzip_path);
        if (t == 1) {
            baseline_nzip = cur_nzip;
        } else {
            REQUIRE(cur_nzip == baseline_nzip);
        }

        nanozip::DecompressOptions dopts;
        dopts.threads = t;
        const auto d_res =
            nanozip::Container::decompress_file(nzip_path.string(), rest_path.string(), dopts);
        REQUIRE(d_res.ok());
        REQUIRE(read_all(rest_path) == raw);
    }

    fs::remove_all(dir);
}

TEST_CASE("Progress callback and cancellation token behave cleanly", "[scalability][cancel]") {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "nanozip_phase3_cancel_test";
    fs::remove_all(dir);
    fs::create_directories(dir);

    const fs::path src = dir / "input.bin";
    const fs::path dst = dir / "output.nzip";
    std::vector<uint8_t> raw(1024 * 1024, 'K');
    {
        std::ofstream out(src, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(raw.data()),
                  static_cast<std::streamsize>(raw.size()));
    }

    // Progress monotonically reaches 100
    double last_pct = -1.0;
    int calls = 0;
    nanozip::CompressOptions copts;
    copts.block_size = 64 * 1024;
    copts.threads = 2;
    copts.on_progress = [&](double pct, nanozip::Stage) {
        REQUIRE(pct >= last_pct);
        last_pct = pct;
        ++calls;
    };
    const auto ok_res = nanozip::Container::compress_file(src.string(), dst.string(), copts);
    REQUIRE(ok_res.ok());
    REQUIRE(calls >= 2);
    REQUIRE(last_pct == Catch::Approx(100.0));

    // Cancel mid-operation removes partial output and returns Cancelled
    std::atomic<bool> cancel{false};
    nanozip::CompressOptions cancel_opts;
    cancel_opts.block_size = 64 * 1024;
    cancel_opts.threads = 2;
    cancel_opts.cancel = &cancel;
    cancel_opts.on_progress = [&](double pct, nanozip::Stage) {
        if (pct > 10.0) {
            cancel.store(true);
        }
    };
    const fs::path cancel_dst = dir / "cancelled.nzip";
    const auto cancel_res =
        nanozip::Container::compress_file(src.string(), cancel_dst.string(), cancel_opts);
    REQUIRE_FALSE(cancel_res.ok());
    REQUIRE(cancel_res.error().code == nanozip::ErrorCode::Cancelled);
    REQUIRE_FALSE(fs::exists(cancel_dst));

    fs::remove_all(dir);
}

TEST_CASE("Package-merge caps extreme skewed Fibonacci frequencies at 15 bits",
          "[scalability][package-merge]") {
    // 25 symbols with Fibonacci weights would reach length 24 unconstrained
    nanozip::Frequencies freq;
    uint64_t a = 1;
    uint64_t b = 1;
    for (uint8_t s = 0; s < 25; ++s) {
        freq.counts[s] = a;
        freq.total_bytes += a;
        ++freq.unique_symbols;
        const uint64_t next = a + b;
        a = b;
        b = next;
    }

    const auto unconstrained = nanozip::HuffmanBuilder::build(freq);
    REQUIRE(unconstrained.max_length > 15);

    const auto limited = nanozip::HuffmanBuilder::build_length_limited(freq, 15);
    REQUIRE(nanozip::CanonicalCoder::is_valid_kraft(limited));
    for (uint8_t len : limited) {
        REQUIRE(len <= 15);
    }
}
