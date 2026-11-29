#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace nanozip::server {

struct BenchToolResult {
    std::string tool;
    uint64_t size = 0;
    double compress_ms = 0.0;
    double decompress_ms = 0.0;
};

struct BenchReport {
    uint64_t original_size = 0;
    std::vector<BenchToolResult> results;
    std::vector<std::string> skipped;
};

struct CorpusBenchItem {
    std::string name;
    uint64_t original_size = 0;
    std::vector<BenchToolResult> results;
};

struct CorpusBenchReport {
    std::vector<CorpusBenchItem> corpora;
    std::vector<std::string> skipped;
};

class BenchmarkRunner {
public:
    [[nodiscard]] static BenchReport run_on_file(const std::string& input_path);
    [[nodiscard]] static CorpusBenchReport run_sample_corpus();
};

}  // namespace nanozip::server
