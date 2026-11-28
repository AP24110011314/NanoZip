#include "catch_amalgamated.hpp"
#include "nanozip/container.hpp"

#include <random>
#include <vector>

TEST_CASE("Container mutation fuzzer never crashes or hangs on malformed .nzip", "[fuzz][container]") {
    std::vector<std::vector<uint8_t>> seeds;

    // Seed 1: empty
    seeds.push_back(nanozip::Container::compress_bytes({}).value());
    // Seed 2: single symbol
    seeds.push_back(nanozip::Container::compress_bytes(std::vector<uint8_t>(200, 'A')).value());
    // Seed 3: sparse Huffman
    std::vector<uint8_t> sparse_in(500);
    for (std::size_t i = 0; i < sparse_in.size(); ++i) {
        sparse_in[i] = static_cast<uint8_t>('A' + (i % 5));
    }
    seeds.push_back(nanozip::Container::compress_bytes(sparse_in).value());
    // Seed 4: dense Huffman with metadata + multiple blocks
    std::vector<uint8_t> multi_in(2500);
    for (std::size_t i = 0; i < multi_in.size(); ++i) {
        multi_in[i] = static_cast<uint8_t>(i % 100);
    }
    nanozip::CompressOptions copts;
    copts.block_size = 1024;
    copts.include_metadata = true;
    copts.filename = "multi.bin";
    seeds.push_back(nanozip::Container::compress_bytes(multi_in, copts).value());

    nanozip::DecompressOptions dopts;
    dopts.max_output_bytes = 4U * 1024U * 1024U;
    dopts.max_block_bytes = 1024U * 1024U;

    std::mt19937 rng(20261129);
    for (int iter = 0; iter < 3000; ++iter) {
        std::vector<uint8_t> mutated = seeds[static_cast<std::size_t>(iter) % seeds.size()];
        const int mode = iter % 4;
        if (mode == 0 && !mutated.empty()) {
            // Flip random bit
            const std::size_t idx = rng() % mutated.size();
            mutated[idx] ^= static_cast<uint8_t>(1U << (rng() % 8));
        } else if (mode == 1 && !mutated.empty()) {
            // Truncate to random length
            mutated.resize(rng() % mutated.size());
        } else if (mode == 2) {
            // Overwrite 1-4 bytes with random values
            for (int k = 0; k < 3 && !mutated.empty(); ++k) {
                mutated[rng() % mutated.size()] = static_cast<uint8_t>(rng() & 0xFFU);
            }
        } else {
            // Pure random garbage buffer
            mutated.resize(rng() % 128);
            for (auto& b : mutated) {
                b = static_cast<uint8_t>(rng() & 0xFFU);
            }
        }

        auto res = nanozip::Container::decompress_bytes(mutated, dopts);
        if (!res.ok()) {
            REQUIRE(res.error().code != nanozip::ErrorCode::Ok);
            REQUIRE_FALSE(res.error().message.empty());
        }
    }
}
