#include "catch_amalgamated.hpp"
#include "nanozip/analyzer.hpp"

#include <sstream>
#include <string>
#include <vector>

TEST_CASE("Analyzer handles empty input", "[analyzer]") {
    const auto freq = nanozip::Analyzer::analyze(nullptr, 0);
    REQUIRE(freq.total_bytes == 0);
    REQUIRE(freq.unique_symbols == 0);
    REQUIRE(freq.entropy == Catch::Approx(0.0));
}

TEST_CASE("Analyzer counts brief example and computes entropy", "[analyzer]") {
    const std::string input = "AAAAABBBBCCCDDE";
    const std::vector<uint8_t> bytes(input.begin(), input.end());
    const auto freq = nanozip::Analyzer::analyze(bytes);

    REQUIRE(freq.total_bytes == 15);
    REQUIRE(freq.unique_symbols == 5);
    REQUIRE(freq.counts[static_cast<uint8_t>('A')] == 5);
    REQUIRE(freq.counts[static_cast<uint8_t>('B')] == 4);
    REQUIRE(freq.counts[static_cast<uint8_t>('C')] == 3);
    REQUIRE(freq.counts[static_cast<uint8_t>('D')] == 2);
    REQUIRE(freq.counts[static_cast<uint8_t>('E')] == 1);
    REQUIRE(freq.entropy == Catch::Approx(2.149255).margin(0.001));

    std::istringstream iss(input);
    const auto stream_res = nanozip::Analyzer::analyze_stream(iss);
    REQUIRE(stream_res.ok());
    REQUIRE(stream_res.value().counts == freq.counts);
    REQUIRE(stream_res.value().total_bytes == freq.total_bytes);
    REQUIRE(stream_res.value().entropy == Catch::Approx(freq.entropy));
}

TEST_CASE("Analyzer handles all 256 uniform byte values", "[analyzer]") {
    std::vector<uint8_t> bytes;
    bytes.reserve(256 * 4);
    for (int r = 0; r < 4; ++r) {
        for (int b = 0; b < 256; ++b) {
            bytes.push_back(static_cast<uint8_t>(b));
        }
    }

    const auto freq = nanozip::Analyzer::analyze(bytes);
    REQUIRE(freq.total_bytes == 1024);
    REQUIRE(freq.unique_symbols == 256);
    REQUIRE(freq.entropy == Catch::Approx(8.0));
}
