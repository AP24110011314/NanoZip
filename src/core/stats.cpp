#include "nanozip/stats.hpp"

#include <iomanip>
#include <sstream>

namespace nanozip {

void Stats::finalize_derived() noexcept {
    space_saved = static_cast<int64_t>(original_size) - static_cast<int64_t>(compressed_size);
    if (original_size > 0) {
        percent_saved =
            (static_cast<double>(space_saved) / static_cast<double>(original_size)) * 100.0;
        bits_per_byte =
            (static_cast<double>(compressed_size) * 8.0) / static_cast<double>(original_size);
    } else {
        percent_saved = 0.0;
        bits_per_byte = 0.0;
    }

    if (compressed_size > 0 && original_size > 0) {
        ratio = static_cast<double>(original_size) / static_cast<double>(compressed_size);
    } else {
        ratio = 0.0;
    }

    if (avg_code_length > 0.0 && entropy > 0.0) {
        efficiency = entropy / avg_code_length;
    } else {
        efficiency = 0.0;
    }

    if (duration_ms > 0.0 && original_size > 0) {
        const double mb = static_cast<double>(original_size) / (1024.0 * 1024.0);
        const double secs = duration_ms / 1000.0;
        throughput_mbps = mb / secs;
    } else {
        throughput_mbps = 0.0;
    }
}

std::string Stats::algo_name(uint8_t algo, bool stored_fallback) {
    if (stored_fallback || algo == 0) {
        return stored_fallback && algo != 0 ? "stored (fallback)" : "stored";
    }
    switch (algo) {
        case 1:
            return "huffman";
        case 2:
            return "lz77h";
        case 3:
            return "adaptive";
        default:
            return "unknown";
    }
}

std::string Stats::format_bytes(uint64_t bytes) {
    static constexpr const char* kUnits[] = {"B", "KiB", "MiB", "GiB", "TiB"};
    double val = static_cast<double>(bytes);
    int unit = 0;
    while (val >= 1024.0 && unit < 4) {
        val /= 1024.0;
        ++unit;
    }
    std::ostringstream oss;
    if (unit == 0) {
        oss << bytes << " B";
    } else {
        oss << std::fixed << std::setprecision(2) << val << ' ' << kUnits[unit];
    }
    return oss.str();
}

}  // namespace nanozip
