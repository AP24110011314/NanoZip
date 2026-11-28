#include "nanozip/analyzer.hpp"

#include <cmath>
#include <istream>

namespace nanozip {

double Analyzer::compute_entropy(const std::array<uint64_t, 256>& counts,
                                 uint64_t total) noexcept {
    if (total == 0) {
        return 0.0;
    }

    const double total_d = static_cast<double>(total);
    double entropy = 0.0;
    for (uint64_t count : counts) {
        if (count == 0) {
            continue;
        }
        const double p = static_cast<double>(count) / total_d;
        entropy -= p * std::log2(p);
    }
    return entropy;
}

Frequencies Analyzer::analyze(const uint8_t* data, std::size_t size) {
    Frequencies freq;
    if (data == nullptr || size == 0) {
        return freq;
    }

    for (std::size_t i = 0; i < size; ++i) {
        ++freq.counts[data[i]];
    }
    freq.total_bytes = static_cast<uint64_t>(size);

    uint16_t unique = 0;
    for (uint64_t count : freq.counts) {
        if (count > 0) {
            ++unique;
        }
    }
    freq.unique_symbols = unique;
    freq.entropy = compute_entropy(freq.counts, freq.total_bytes);
    return freq;
}

Frequencies Analyzer::analyze(const std::vector<uint8_t>& data) {
    return analyze(data.data(), data.size());
}

Result<Frequencies> Analyzer::analyze_stream(std::istream& in) {
    Frequencies freq;
    std::array<char, 65536> buf{};

    while (in.good()) {
        in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
        const std::streamsize got = in.gcount();
        if (got > 0) {
            for (std::streamsize i = 0; i < got; ++i) {
                const auto b = static_cast<uint8_t>(buf[static_cast<std::size_t>(i)]);
                ++freq.counts[b];
            }
            freq.total_bytes += static_cast<uint64_t>(got);
        }
        if (in.eof()) {
            break;
        }
    }

    if (in.bad()) {
        return Result<Frequencies>::failure(ErrorCode::ReadError, "Failed while reading stream");
    }

    uint16_t unique = 0;
    for (uint64_t count : freq.counts) {
        if (count > 0) {
            ++unique;
        }
    }
    freq.unique_symbols = unique;
    freq.entropy = compute_entropy(freq.counts, freq.total_bytes);
    return Result<Frequencies>::success(std::move(freq));
}

}  // namespace nanozip
