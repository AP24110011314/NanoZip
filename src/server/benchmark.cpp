#include "server/benchmark.hpp"

#include "nanozip/container.hpp"

#include <chrono>
#include <cstdlib>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <sys/wait.h>
#include <unistd.h>

namespace nanozip::server {

namespace fs = std::filesystem;

namespace {

bool find_executable(const std::string& name) {
    const char* path_env = std::getenv("PATH");
    if (path_env == nullptr) {
        return false;
    }
    std::stringstream ss(path_env);
    std::string dir;
    while (std::getline(ss, dir, ':')) {
        if (dir.empty()) {
            continue;
        }
        const fs::path candidate = fs::path(dir) / name;
        if (::access(candidate.c_str(), X_OK) == 0) {
            return true;
        }
    }
    return false;
}

// Run external tool directly via fork/execvp without invoking a shell.
bool exec_tool(const std::vector<std::string>& argv, const std::string& stdin_path,
               const std::string& stdout_path, double& elapsed_ms) {
    const auto t0 = std::chrono::steady_clock::now();
    const pid_t pid = ::fork();
    if (pid < 0) {
        return false;
    }
    if (pid == 0) {
        if (!stdin_path.empty()) {
            const int fd_in = ::open(stdin_path.c_str(), O_RDONLY);
            if (fd_in < 0 || ::dup2(fd_in, STDIN_FILENO) < 0) {
                if (fd_in >= 0) {
                    ::close(fd_in);
                }
                ::_exit(127);
            }
            ::close(fd_in);
        }
        if (!stdout_path.empty()) {
            const int fd_out = ::open(stdout_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
            if (fd_out < 0 || ::dup2(fd_out, STDOUT_FILENO) < 0) {
                if (fd_out >= 0) {
                    ::close(fd_out);
                }
                ::_exit(127);
            }
            ::close(fd_out);
        } else {
            const int fd_null = ::open("/dev/null", O_WRONLY);
            if (fd_null >= 0) {
                if (::dup2(fd_null, STDOUT_FILENO) < 0) {
                    ::close(fd_null);
                    ::_exit(127);
                }
                ::close(fd_null);
            }
        }
        const int fd_err = ::open("/dev/null", O_WRONLY);
        if (fd_err >= 0) {
            if (::dup2(fd_err, STDERR_FILENO) < 0) {
                ::close(fd_err);
                ::_exit(127);
            }
            ::close(fd_err);
        }

        std::vector<char*> c_argv;
        c_argv.reserve(argv.size() + 1);
        for (const auto& s : argv) {
            c_argv.push_back(const_cast<char*>(s.c_str()));
        }
        c_argv.push_back(nullptr);
        ::execvp(c_argv[0], c_argv.data());
        ::_exit(127);
    }

    int status = 0;
    if (::waitpid(pid, &status, 0) < 0) {
        return false;
    }
    const auto t1 = std::chrono::steady_clock::now();
    elapsed_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

struct ScopedBenchDir {
    fs::path dir;
    ScopedBenchDir() {
        const auto now_ns = std::chrono::steady_clock::now().time_since_epoch().count();
        dir = fs::temp_directory_path() / ("nanozip_bench_" + std::to_string(now_ns) + "_" +
                                           std::to_string(::getpid()));
        std::error_code ec;
        fs::create_directories(dir, ec);
    }
    ~ScopedBenchDir() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

}  // namespace

BenchReport BenchmarkRunner::run_on_file(const std::string& input_path) {
    BenchReport report;
    std::error_code ec;
    if (!fs::exists(input_path, ec) || !fs::is_regular_file(input_path, ec)) {
        return report;
    }
    report.original_size = fs::file_size(input_path, ec);

    ScopedBenchDir work;
    const fs::path nzip_out = work.dir / "out.nzip";
    const fs::path nzip_rest = work.dir / "restored.bin";

    // NanoZip Huffman & LZ77+Huffman (1 thread)
    for (const auto& entry : {std::pair<Algo, const char*>{Algo::Huffman, "nanozip-huffman"},
                              std::pair<Algo, const char*>{Algo::Lz77h, "nanozip-lz77h"}}) {
        CompressOptions copts;
        copts.algo = entry.first;
        copts.threads = 1;
        const auto c_res = Container::compress_file(input_path, nzip_out.string(), copts);
        if (c_res.ok()) {
            DecompressOptions dopts;
            dopts.threads = 1;
            const auto d_res =
                Container::decompress_file(nzip_out.string(), nzip_rest.string(), dopts);
            BenchToolResult r;
            r.tool = entry.second;
            r.size = c_res.value().compressed_size;
            r.compress_ms = c_res.value().duration_ms;
            r.decompress_ms = d_res.ok() ? d_res.value().duration_ms : 0.0;
            report.results.push_back(std::move(r));
        }
    }

    // External stream tools: gzip -9, bzip2 -9, xz -6
    struct StreamTool {
        const char* bin;
        const char* label;
        const char* flag;
    };
    const StreamTool stream_tools[] = {
        {"gzip", "gzip -9", "-9"},
        {"bzip2", "bzip2 -9", "-9"},
        {"xz", "xz -6", "-6"},
    };

    for (const auto& st : stream_tools) {
        if (!find_executable(st.bin)) {
            report.skipped.push_back(std::string(st.bin) + " (not installed)");
            continue;
        }
        const fs::path comp_file = work.dir / (std::string("out.") + st.bin);
        const fs::path dec_file = work.dir / (std::string("dec.") + st.bin);
        double cms = 0.0;
        double dms = 0.0;
        if (exec_tool({st.bin, st.flag, "-c"}, input_path, comp_file.string(), cms)) {
            exec_tool({st.bin, "-d", "-c"}, comp_file.string(), dec_file.string(), dms);
            BenchToolResult r;
            r.tool = st.label;
            r.size = fs::file_size(comp_file, ec);
            r.compress_ms = cms;
            r.decompress_ms = dms;
            report.results.push_back(std::move(r));
        } else {
            report.skipped.push_back(std::string(st.bin) + " (execution failed)");
        }
    }

    // zip / unzip
    if (!find_executable("zip") || !find_executable("unzip")) {
        report.skipped.push_back("zip (not installed)");
    } else {
        const fs::path zip_in = work.dir / "input_for_zip.bin";
        const fs::path zip_out = work.dir / "out.zip";
        const fs::path unzip_dir = work.dir / "unzipped";
        fs::copy_file(input_path, zip_in, fs::copy_options::overwrite_existing, ec);
        fs::create_directories(unzip_dir, ec);
        double cms = 0.0;
        double dms = 0.0;
        if (exec_tool({"zip", "-9", "-j", "-q", zip_out.string(), zip_in.string()}, "", "", cms)) {
            exec_tool({"unzip", "-q", "-o", zip_out.string(), "-d", unzip_dir.string()}, "", "",
                      dms);
            BenchToolResult r;
            r.tool = "zip -9";
            r.size = fs::file_size(zip_out, ec);
            r.compress_ms = cms;
            r.decompress_ms = dms;
            report.results.push_back(std::move(r));
        } else {
            report.skipped.push_back("zip (execution failed)");
        }
    }

    return report;
}

CorpusBenchReport BenchmarkRunner::run_sample_corpus() {
    CorpusBenchReport full;
    ScopedBenchDir work;

    struct SampleSpec {
        std::string name;
        std::vector<uint8_t> bytes;
    };

    std::vector<SampleSpec> samples;

    // 1. English prose (64 KiB)
    {
        const std::string prose =
            "Huffman coding is an optimal prefix-free entropy encoding method. "
            "Canonical Huffman codes represent symbol tables compactly using bit lengths. ";
        std::vector<uint8_t> buf;
        while (buf.size() < 65536) {
            buf.insert(buf.end(), prose.begin(), prose.end());
        }
        buf.resize(65536);
        samples.push_back({"english_64k.txt", std::move(buf)});
    }

    // 2. CSV / log table (64 KiB)
    {
        std::vector<uint8_t> buf;
        for (int i = 0; buf.size() < 65536; ++i) {
            const std::string row = "2026-11-29T10:00:00Z,INFO,worker-1,ok," +
                                    std::to_string((i * 17) % 100) + "\n";
            buf.insert(buf.end(), row.begin(), row.end());
        }
        buf.resize(65536);
        samples.push_back({"logs_64k.csv", std::move(buf)});
    }

    // 3. Repeated byte (64 KiB)
    samples.push_back({"repeated_64k.bin", std::vector<uint8_t>(65536, 'A')});

    // 4. Random incompressible (64 KiB)
    {
        std::mt19937 rng(42);
        std::uniform_int_distribution<int> dist(0, 255);
        std::vector<uint8_t> buf(65536);
        for (auto& b : buf) {
            b = static_cast<uint8_t>(dist(rng));
        }
        samples.push_back({"random_64k.bin", std::move(buf)});
    }

    for (const auto& s : samples) {
        const fs::path p = work.dir / s.name;
        {
            std::ofstream out(p, std::ios::binary | std::ios::trunc);
            out.write(reinterpret_cast<const char*>(s.bytes.data()),
                      static_cast<std::streamsize>(s.bytes.size()));
        }
        BenchReport rep = run_on_file(p.string());
        if (full.skipped.empty() && !rep.skipped.empty()) {
            full.skipped = rep.skipped;
        }
        CorpusBenchItem item;
        item.name = s.name;
        item.original_size = rep.original_size;
        item.results = std::move(rep.results);
        full.corpora.push_back(std::move(item));
    }

    return full;
}

}  // namespace nanozip::server
