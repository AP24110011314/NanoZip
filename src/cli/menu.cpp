#include "cli/menu.hpp"

#include "nanozip/analyzer.hpp"
#include "nanozip/archive.hpp"
#include "nanozip/bitio.hpp"
#include "nanozip/canonical.hpp"
#include "nanozip/container.hpp"
#include "nanozip/crypto.hpp"
#include "nanozip/huffman.hpp"
#include "nanozip/nanozip.hpp"
#include "server/benchmark.hpp"
#include "server/http_server.hpp"

#include <atomic>
#include <chrono>
#include <csignal>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <thread>

namespace nanozip::cli {

namespace fs = std::filesystem;

namespace {

std::string default_compress_output(const std::string& input_path) {
    if (input_path == "-") {
        return "-";
    }
    return input_path + ".nzip";
}

std::string default_decompress_output(const std::string& input_path) {
    if (input_path == "-") {
        return "-";
    }
    const std::string suffix = ".nzip";
    if (input_path.size() > suffix.size() &&
        input_path.compare(input_path.size() - suffix.size(), suffix.size(), suffix) == 0) {
        return input_path.substr(0, input_path.size() - suffix.size());
    }
    return input_path + ".out";
}

bool is_nzip_file_header(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) {
        return false;
    }
    char magic[4]{};
    return in.read(magic, 4) && magic[0] == 'N' && magic[1] == 'Z' && magic[2] == 'I' &&
           magic[3] == 'P';
}

Result<Frequencies> analyze_file_stream(const std::string& path) {
    std::error_code ec;
    if (!fs::exists(path, ec)) {
        return Result<Frequencies>::failure(ErrorCode::FileNotFound,
                                            "Input file does not exist: " + path);
    }
    if (fs::is_directory(path, ec)) {
        return Result<Frequencies>::failure(ErrorCode::UnsupportedType,
                                            "Path is a directory: " + path);
    }
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) {
        return Result<Frequencies>::failure(ErrorCode::ReadError, "Cannot open file: " + path);
    }
    return Analyzer::analyze_stream(in);
}

std::string trim(const std::string& s) {
    const auto first = s.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) {
        return "";
    }
    const auto last = s.find_last_not_of(" \t\r\n");
    return s.substr(first, last - first + 1);
}

std::string prompt_line(const std::string& prompt) {
    std::cout << prompt << std::flush;
    std::string line;
    if (!std::getline(std::cin, line)) {
        return "";
    }
    return trim(line);
}

}  // namespace

int exit_code_for(ErrorCode code) noexcept {
    if (code == ErrorCode::Ok) {
        return 0;
    }
    const int raw = static_cast<int>(code);
    return (raw / 1000) * 10 + (raw % 100);
}

void print_error(std::ostream& err_out, const Error& err) {
    err_out << "Error [" << static_cast<int>(err.code) << ' ' << error_name(err.code)
            << "]: " << err.message << '\n';
    if (!err.hint.empty()) {
        err_out << "Hint: " << err.hint << '\n';
    }
}

void print_stats(std::ostream& out, const Stats& stats, bool is_decompress) {
    out << std::fixed << std::setprecision(2);
    out << "Original size   : " << stats.original_size << " B ("
        << Stats::format_bytes(stats.original_size) << ")\n";
    out << "Compressed size : " << stats.compressed_size << " B ("
        << Stats::format_bytes(stats.compressed_size) << ")\n";
    out << "Space saved     : " << stats.space_saved << " B (" << stats.percent_saved << "%)\n";
    out << "Ratio           : " << stats.ratio << "x\n";
    out << "Bits per byte   : " << stats.bits_per_byte << "\n";
    out << "Algorithm       : " << Stats::algo_name(stats.algo, stats.stored_fallback) << "\n";
    out << "Blocks          : " << stats.block_count << " (block size "
        << Stats::format_bytes(stats.block_size) << ")\n";

    std::ostringstream crc_oss;
    crc_oss << std::hex << std::setw(8) << std::setfill('0') << stats.orig_crc32;
    out << "Original CRC-32 : 0x" << crc_oss.str() << "\n";

    if (stats.entropy > 0.0 || stats.original_size > 0) {
        if (stats.entropy > 0.0) {
            out << "Entropy         : " << std::setprecision(3) << stats.entropy << " bits/byte\n";
        }
        if (stats.avg_code_length > 0.0) {
            out << "Avg code length : " << std::setprecision(3) << stats.avg_code_length
                << " bits/byte\n";
            out << "Efficiency      : " << std::setprecision(1) << (stats.efficiency * 100.0)
                << "%\n";
        }
    }
    if (stats.has_metadata) {
        out << "Metadata name   : " << stats.filename << "\n";
    }
    if (stats.encrypted) {
        out << "Encrypted       : yes (Argon2id + XChaCha20-Poly1305)\n";
    }
    if (stats.duration_ms > 0.0) {
        out << std::setprecision(2) << "Duration        : " << stats.duration_ms << " ms";
        if (stats.throughput_mbps > 0.0) {
            out << " (" << stats.throughput_mbps << " MiB/s)";
        }
        out << "\n";
    }
    if (!is_decompress && stats.stored_fallback && stats.original_size > 0) {
        out << "Note: File did not shrink (too small or too random); stored without loss.\n";
    }
}

int cmd_compress(const std::string& input_path, const std::string& output_path,
                 const std::string& algo_str, uint32_t block_kb, uint32_t threads, bool rle,
                 bool metadata, const std::string& password, KdfPreset kdf_preset) {
    CompressOptions opts;
    if (algo_str == "huffman" || algo_str.empty()) {
        opts.algo = Algo::Huffman;
    } else if (algo_str == "stored") {
        opts.algo = Algo::Stored;
    } else if (algo_str == "lz77h") {
        opts.algo = Algo::Lz77h;
    } else if (algo_str == "auto") {
        opts.algo = Algo::Adaptive;
    } else {
        print_error(std::cerr, Error{ErrorCode::UnsupportedType,
                                     "Unknown algorithm: " + algo_str,
                                     "Supported: huffman, lz77h, auto, stored"});
        return exit_code_for(ErrorCode::UnsupportedType);
    }

    if (block_kb < 1 || block_kb > 65536) {
        print_error(std::cerr,
                    Error{ErrorCode::SizeLimit, "Block size KB must be between 1 and 65536", ""});
        return exit_code_for(ErrorCode::SizeLimit);
    }
    opts.block_size = block_kb * 1024U;
    opts.threads = threads;
    opts.rle = rle;
    opts.password = password;
    opts.kdf_preset = kdf_preset;

    std::error_code ec;
    if (input_path != "-" && fs::is_directory(input_path, ec)) {
        if (!opts.password.empty()) {
            secure_zero(opts.password);
            print_error(std::cerr,
                        Error{ErrorCode::UnsupportedType,
                              "Password encryption applies to .nzip files, not .nzar directories",
                              "Archive the directory first or encrypt individual .nzip files."});
            return exit_code_for(ErrorCode::UnsupportedType);
        }
        std::string out_nzar = output_path;
        if (out_nzar.empty()) {
            fs::path p(input_path);
            if (p.filename().empty()) {
                p = p.parent_path();
            }
            out_nzar = (p.empty() ? "archive" : p.string()) + ".nzar";
        }
        auto a_res = Archive::create_from_directory(input_path, out_nzar, opts);
        if (!a_res.ok()) {
            print_error(std::cerr, a_res.error());
            return exit_code_for(a_res.error().code);
        }
        const ArchiveStats& as = a_res.value();
        std::cout << "Archived -> " << out_nzar << "\n\n"
                  << "Entries         : " << as.entry_count << " (" << as.file_count << " files, "
                  << as.dir_count << " dirs)\n"
                  << "Original total  : " << as.total_original_size << " B ("
                  << Stats::format_bytes(as.total_original_size) << ")\n"
                  << "Archive size    : " << as.archive_size << " B ("
                  << Stats::format_bytes(as.archive_size) << ")\n"
                  << "Duration        : " << std::fixed << std::setprecision(2) << as.duration_ms
                  << " ms\n";
        return 0;
    }

    opts.include_metadata = metadata && (input_path != "-");
    if (opts.include_metadata) {
        opts.filename = fs::path(input_path).filename().string();
    }

    const std::string out = output_path.empty() ? default_compress_output(input_path) : output_path;
    auto res = Container::compress_file(input_path, out, opts);
    secure_zero(opts.password);
    if (!res.ok()) {
        print_error(std::cerr, res.error());
        return exit_code_for(res.error().code);
    }

    if (out != "-") {
        std::cout << "Compressed -> " << out << "\n\n";
        print_stats(std::cout, res.value(), false);
    }
    return 0;
}

int cmd_list(const std::string& nzar_path) {
    auto res = Archive::list(nzar_path);
    if (!res.ok()) {
        print_error(std::cerr, res.error());
        return exit_code_for(res.error().code);
    }
    const auto& entries = res.value();
    std::cout << "Archive: " << nzar_path << " (" << entries.size() << " entries)\n\n";
    std::cout << std::left << std::setw(6) << "Kind" << std::right << std::setw(12) << "Orig (B)"
              << std::setw(12) << "Comp (B)"
              << "  Path\n";
    std::cout << std::string(60, '-') << '\n';
    for (const auto& e : entries) {
        std::cout << std::left << std::setw(6)
                  << (e.kind == EntryKind::Directory ? "dir" : "file") << std::right
                  << std::setw(12) << e.size << std::setw(12) << e.comp_size << "  " << e.path
                  << '\n';
    }
    return 0;
}

int cmd_extract(const std::string& nzar_path, const std::string& dest_dir,
                const std::string& only_path, const std::string& conflict_policy) {
    ArchiveExtractOptions opts;
    if (conflict_policy == "skip") {
        opts.on_conflict = CollisionPolicy::Skip;
    } else if (conflict_policy == "rename") {
        opts.on_conflict = CollisionPolicy::Rename;
    } else {
        opts.on_conflict = CollisionPolicy::Overwrite;
    }
    if (!only_path.empty()) {
        opts.only_paths.push_back(only_path);
    }

    const std::string target = dest_dir.empty() ? "." : dest_dir;
    auto res = Archive::extract(nzar_path, target, opts);
    if (!res.ok()) {
        print_error(std::cerr, res.error());
        return exit_code_for(res.error().code);
    }
    const ArchiveStats& as = res.value();
    std::cout << "Extracted -> " << target << "\n\n"
              << "Entries         : " << as.entry_count << " (" << as.file_count << " files, "
              << as.dir_count << " dirs)\n"
              << "Restored total  : " << as.total_original_size << " B ("
              << Stats::format_bytes(as.total_original_size) << ")\n"
              << "Duration        : " << std::fixed << std::setprecision(2) << as.duration_ms
              << " ms\n";
    return 0;
}

int cmd_decompress(const std::string& input_path, const std::string& output_path, uint32_t threads,
                   uint64_t max_output_mb, const std::string& password) {
    DecompressOptions opts;
    opts.threads = threads;
    opts.password = password;
    if (max_output_mb > 0) {
        opts.max_output_bytes = max_output_mb * 1024ULL * 1024ULL;
    }

    const std::string out =
        output_path.empty() ? default_decompress_output(input_path) : output_path;
    auto res = Container::decompress_file(input_path, out, opts);
    secure_zero(opts.password);
    if (!res.ok()) {
        print_error(std::cerr, res.error());
        return exit_code_for(res.error().code);
    }

    if (out != "-") {
        std::cout << "Decompressed -> " << out << "\n\n";
        print_stats(std::cout, res.value(), true);
    }
    return 0;
}

int cmd_stats(const std::string& path) {
    std::error_code ec;
    if (!fs::exists(path, ec)) {
        const Error err{ErrorCode::FileNotFound, "File does not exist: " + path, ""};
        print_error(std::cerr, err);
        return exit_code_for(err.code);
    }

    const bool has_nzip_ext =
        path.size() >= 5 && path.compare(path.size() - 5, 5, ".nzip") == 0;
    if (has_nzip_ext || is_nzip_file_header(path)) {
        auto res = Container::inspect_file(path);
        if (!res.ok()) {
            print_error(std::cerr, res.error());
            return exit_code_for(res.error().code);
        }
        std::cout << "Archive Statistics: " << path << "\n\n";
        print_stats(std::cout, res.value(), false);
        return 0;
    }

    auto freq_res = analyze_file_stream(path);
    if (!freq_res.ok()) {
        print_error(std::cerr, freq_res.error());
        return exit_code_for(freq_res.error().code);
    }
    const Frequencies& freq = freq_res.value();
    const CodeLengths lengths = HuffmanBuilder::build_length_limited(freq, 15);
    uint64_t est_bits = 0;
    for (uint16_t s = 0; s < 256; ++s) {
        est_bits += freq.counts[s] * static_cast<uint64_t>(lengths[s]);
    }
    const uint64_t est_payload = (freq.unique_symbols <= 1) ? 1ULL : ((est_bits + 7ULL) / 8ULL);

    std::cout << "Input Analysis: " << path << "\n\n";
    std::cout << std::fixed << std::setprecision(3);
    std::cout << "Size            : " << freq.total_bytes << " B ("
              << Stats::format_bytes(freq.total_bytes) << ")\n";
    std::cout << "Unique bytes    : " << freq.unique_symbols << " / 256\n";
    std::cout << "Entropy         : " << freq.entropy << " bits/byte\n";
    std::cout << "Estimated bits  : " << est_bits << " bits (~" << est_payload
              << " B payload before header)\n";
    return 0;
}

int cmd_codes(const std::string& input_path, CodesFormat format) {
    auto freq_res = analyze_file_stream(input_path);
    if (!freq_res.ok()) {
        print_error(std::cerr, freq_res.error());
        return exit_code_for(freq_res.error().code);
    }
    const Frequencies& freq = freq_res.value();
    const CodeLengths lengths = HuffmanBuilder::build_length_limited(freq, 15);
    auto codes_res = CanonicalCoder::build_codes(lengths);
    if (!codes_res.ok()) {
        print_error(std::cerr, codes_res.error());
        return exit_code_for(codes_res.error().code);
    }
    print_codes(std::cout, freq, lengths, codes_res.value(), format);
    return 0;
}

int cmd_tree(const std::string& input_path) {
    auto freq_res = analyze_file_stream(input_path);
    if (!freq_res.ok()) {
        print_error(std::cerr, freq_res.error());
        return exit_code_for(freq_res.error().code);
    }
    const Frequencies& freq = freq_res.value();
    const HuffmanTreeResult tree = HuffmanBuilder::build(freq);
    print_ascii_tree(std::cout, tree, freq);
    return 0;
}

int cmd_verify(const std::string& nzip_path, const std::string& password) {
    DecompressOptions opts;
    opts.password = password;
    auto res = Container::verify_file(nzip_path, opts);
    secure_zero(opts.password);
    if (!res.ok()) {
        print_error(std::cerr, res.error());
        return exit_code_for(res.error().code);
    }
    const Stats& s = res.value();
    std::ostringstream crc_oss;
    crc_oss << std::hex << std::setw(8) << std::setfill('0') << s.orig_crc32;
    std::cout << "OK: " << nzip_path << " | originalSize=" << s.original_size
              << " B | blocks=" << s.block_count << " | crc=" << crc_oss.str() << '\n';
    return 0;
}

int cmd_adaptive(const std::string& input_path) {
    std::error_code ec;
    if (!fs::exists(input_path, ec)) {
        const Error err{ErrorCode::FileNotFound, "File does not exist: " + input_path, ""};
        print_error(std::cerr, err);
        return exit_code_for(err.code);
    }
    if (fs::is_directory(input_path, ec)) {
        const Error err{ErrorCode::UnsupportedType, "Path is a directory: " + input_path, ""};
        print_error(std::cerr, err);
        return exit_code_for(err.code);
    }
    const uint64_t fsize = fs::file_size(input_path, ec);
    if (ec || fsize > 16ULL * 1024ULL * 1024ULL) {
        const Error err{ErrorCode::SizeLimit,
                        "Adaptive educational demo supports files up to 16 MiB", ""};
        print_error(std::cerr, err);
        return exit_code_for(err.code);
    }

    std::ifstream in(input_path, std::ios::binary);
    if (!in.is_open()) {
        const Error err{ErrorCode::ReadError, "Cannot open file: " + input_path, ""};
        print_error(std::cerr, err);
        return exit_code_for(err.code);
    }
    std::vector<uint8_t> data(static_cast<std::size_t>(fsize));
    if (fsize > 0 && !in.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(fsize))) {
        const Error err{ErrorCode::ReadError, "Failed reading file: " + input_path, ""};
        print_error(std::cerr, err);
        return exit_code_for(err.code);
    }

    auto should_rebuild = [&](std::size_t step) {
        if (data.size() <= 8192) {
            return true;
        }
        return (step < 256) || ((step & 63U) == 63U);
    };

    Frequencies enc_freq;
    enc_freq.counts.fill(1ULL);
    enc_freq.total_bytes = 256ULL;
    enc_freq.unique_symbols = 256;

    CodeLengths enc_len = HuffmanBuilder::build_length_limited(enc_freq, 15);
    auto enc_codes_res = CanonicalCoder::build_codes(enc_len);
    if (!enc_codes_res.ok()) {
        print_error(std::cerr, enc_codes_res.error());
        return exit_code_for(enc_codes_res.error().code);
    }
    CodeTable enc_codes = enc_codes_res.value();

    BitWriter writer;
    std::size_t rebuilds = 1;
    for (std::size_t i = 0; i < data.size(); ++i) {
        const uint8_t b = data[i];
        const CanonicalCode& c = enc_codes[b];
        writer.write_bits(c.code, c.length);
        ++enc_freq.counts[b];
        ++enc_freq.total_bytes;
        if (should_rebuild(i)) {
            enc_len = HuffmanBuilder::build_length_limited(enc_freq, 15);
            enc_codes = CanonicalCoder::build_codes(enc_len).value();
            ++rebuilds;
        }
    }
    writer.flush();

    Frequencies dec_freq;
    dec_freq.counts.fill(1ULL);
    dec_freq.total_bytes = 256ULL;
    dec_freq.unique_symbols = 256;
    CodeLengths dec_len = HuffmanBuilder::build_length_limited(dec_freq, 15);
    auto dt_res = DecodeTable::build(dec_len);
    if (!dt_res.ok()) {
        print_error(std::cerr, dt_res.error());
        return exit_code_for(dt_res.error().code);
    }
    DecodeTable dt = std::move(dt_res.value());

    BitReader reader(writer.bytes().data(), writer.bytes().size(), writer.bit_count());
    std::vector<uint8_t> restored;
    restored.reserve(data.size());
    for (std::size_t i = 0; i < data.size(); ++i) {
        auto sym_res = dt.decode_one(reader);
        if (!sym_res.ok()) {
            print_error(std::cerr, sym_res.error());
            return exit_code_for(sym_res.error().code);
        }
        const uint8_t sym = sym_res.value();
        restored.push_back(sym);
        ++dec_freq.counts[sym];
        ++dec_freq.total_bytes;
        if (should_rebuild(i)) {
            dec_len = HuffmanBuilder::build_length_limited(dec_freq, 15);
            dt = DecodeTable::build(dec_len).value();
        }
    }

    if (restored != data) {
        const Error err{ErrorCode::DataCorrupt, "Adaptive round-trip verification failed", ""};
        print_error(std::cerr, err);
        return exit_code_for(err.code);
    }

    const uint64_t adaptive_bytes = writer.bytes().size();
    const double bpb = data.empty()
                           ? 0.0
                           : static_cast<double>(writer.bit_count()) / static_cast<double>(data.size());
    std::cout << "Adaptive Huffman (CLI-only educational mode — not written to .nzip)\n\n"
              << "Input file      : " << input_path << '\n'
              << "Original size   : " << data.size() << " B (" << Stats::format_bytes(data.size())
              << ")\n"
              << "Adaptive coded  : " << adaptive_bytes << " B (" << writer.bit_count()
              << " bits, zero header overhead)\n"
              << std::fixed << std::setprecision(3) << "Avg bits/byte   : " << bpb << '\n'
              << "Tree rebuilds   : " << rebuilds << '\n'
              << "Round-trip      : VERIFIED OK (byte-identical)\n";
    return 0;
}

int cmd_bench(const std::string& path) {
    std::error_code ec;
    if (!fs::exists(path, ec)) {
        const Error err{ErrorCode::FileNotFound, "File does not exist: " + path, ""};
        print_error(std::cerr, err);
        return exit_code_for(err.code);
    }

    const auto rep = nanozip::server::BenchmarkRunner::run_on_file(path);
    std::cout << "Benchmark: " << path << " (" << rep.original_size << " B)\n\n";
    std::cout << std::left << std::setw(18) << "Tool" << std::right << std::setw(12)
              << "Size (B)" << std::setw(12) << "Saved %" << std::setw(14) << "Comp (ms)"
              << std::setw(14) << "Decomp (ms)" << '\n';
    std::cout << std::string(70, '-') << '\n';
    for (const auto& r : rep.results) {
        const double saved =
            (rep.original_size > 0)
                ? ((static_cast<double>(rep.original_size) - static_cast<double>(r.size)) /
                   static_cast<double>(rep.original_size)) *
                      100.0
                : 0.0;
        std::cout << std::left << std::setw(18) << r.tool << std::right << std::setw(12) << r.size
                  << std::setw(11) << std::fixed << std::setprecision(2) << saved << '%'
                  << std::setw(14) << std::setprecision(2) << r.compress_ms << std::setw(14)
                  << std::setprecision(2) << r.decompress_ms << '\n';
    }
    if (!rep.skipped.empty()) {
        std::cout << "\nSkipped: ";
        for (std::size_t i = 0; i < rep.skipped.size(); ++i) {
            if (i > 0) {
                std::cout << ", ";
            }
            std::cout << rep.skipped[i];
        }
        std::cout << '\n';
    }
    return 0;
}

namespace {

volatile std::sig_atomic_t g_serve_stop_signal = 0;

void handle_serve_signal(int sig) { g_serve_stop_signal = sig; }

struct ScopedSignalHandlers {
    using HandlerFn = void (*)(int);
    HandlerFn prev_int = SIG_DFL;
    HandlerFn prev_term = SIG_DFL;

    ScopedSignalHandlers() {
        g_serve_stop_signal = 0;
        prev_int = std::signal(SIGINT, handle_serve_signal);
        prev_term = std::signal(SIGTERM, handle_serve_signal);
    }

    ~ScopedSignalHandlers() {
        std::signal(SIGINT, prev_int);
        std::signal(SIGTERM, prev_term);
    }
};

}  // namespace

int cmd_serve(const nanozip::server::ServerConfig& config) {
    if (config.host != "127.0.0.1" && config.host != "::1" && config.host != "localhost") {
        std::cerr << "Warning: Binding to '" << config.host
                  << "' exposes plain HTTP beyond localhost. Keep passwords/sensitive files off untrusted networks.\n";
    }

    nanozip::server::HttpServer srv(config);
    const Error bind_err = srv.bind();
    if (!bind_err.ok()) {
        print_error(std::cerr, bind_err);
        return exit_code_for(bind_err.code);
    }

    ScopedSignalHandlers sig_guard;
    std::atomic<bool> listen_done{false};
    std::thread sig_watcher([&srv, &listen_done]() {
        while (!listen_done.load()) {
            if (g_serve_stop_signal != 0) {
                srv.stop();
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    });

    std::cout << "NanoZip web server running at " << srv.base_url() << '\n'
              << "Open http://localhost:" << srv.actual_port() << " in your browser.\n"
              << "Press Ctrl+C to stop.\n"
              << std::flush;
    srv.listen_blocking();
    listen_done.store(true);
    if (sig_watcher.joinable()) {
        sig_watcher.join();
    }
    if (g_serve_stop_signal != 0) {
        std::cout << "\nNanoZip web server stopped cleanly.\n" << std::flush;
    }
    return 0;
}

int run_interactive_menu() {
    while (true) {
        std::cout << "\n==================================\n"
                  << "          NANOZIP\n"
                  << "==================================\n"
                  << "1. Compress File\n"
                  << "2. Decompress File\n"
                  << "3. View Compression Statistics\n"
                  << "4. Generate Huffman Codes\n"
                  << "5. Verify File\n"
                  << "6. Visualize Huffman Tree\n"
                  << "7. Start Web Interface\n"
                  << "8. Exit\n\n";

        std::cout << "Choice [1-8]: " << std::flush;
        std::string choice;
        if (!std::getline(std::cin, choice)) {
            std::cout << '\n';
            return 0;
        }
        choice = trim(choice);
        if (choice.empty()) {
            continue;
        }

        if (choice == "1") {
            const std::string in_path = prompt_line("Input file path: ");
            if (in_path.empty()) {
                continue;
            }
            const std::string out_path =
                prompt_line("Output .nzip path (blank for " + default_compress_output(in_path) +
                            "): ");
            (void)cmd_compress(in_path, out_path, "huffman", 1024, 0, false, true);
        } else if (choice == "2") {
            const std::string in_path = prompt_line("Input .nzip path: ");
            if (in_path.empty()) {
                continue;
            }
            const std::string out_path =
                prompt_line("Output file path (blank for " + default_decompress_output(in_path) +
                            "): ");
            (void)cmd_decompress(in_path, out_path, 0, 0);
        } else if (choice == "3") {
            const std::string path = prompt_line("File or .nzip path: ");
            if (!path.empty()) {
                (void)cmd_stats(path);
            }
        } else if (choice == "4") {
            const std::string path = prompt_line("Input file path: ");
            if (!path.empty()) {
                (void)cmd_codes(path, CodesFormat::Table);
            }
        } else if (choice == "5") {
            const std::string path = prompt_line("Input .nzip path: ");
            if (!path.empty()) {
                (void)cmd_verify(path);
            }
        } else if (choice == "6") {
            const std::string path = prompt_line("Input file path: ");
            if (!path.empty()) {
                (void)cmd_tree(path);
            }
        } else if (choice == "7") {
            auto cfg = nanozip::server::ServerConfig::from_env();
            (void)cmd_serve(cfg);
        } else if (choice == "8") {
            std::cout << "Goodbye.\n";
            return 0;
        } else {
            std::cout << "Invalid choice '" << choice << "'. Please enter 1-8.\n";
        }
    }
}

}  // namespace nanozip::cli
