#include "cli/menu.hpp"
#include "cli/tree_printer.hpp"
#include "nanozip/nanozip.hpp"
#include "server/config.hpp"

#include <cstdlib>
#include <iostream>
#include <string>

namespace {

void print_help() {
    std::cout << "NanoZip " << nanozip::version() << " - Small files. Zero loss.\n\n"
              << "Usage:\n"
              << "  nanozip                                      Start interactive menu\n"
              << "  nanozip compress <in|dir|-> [-o out] [--algo huffman|lz77h|auto|stored] [--block-size KB] [--threads N] [--rle] [--no-metadata] [--password PW] [--kdf interactive|moderate]\n"
              << "  nanozip decompress <in.nzip|-> [-o out|-] [--threads N] [--max-size MB] [--password PW]\n"
              << "  nanozip list <archive.nzar>\n"
              << "  nanozip extract <archive.nzar> [-o dest_dir] [--only <path>] [--on-conflict overwrite|skip|rename]\n"
              << "  nanozip stats <file.nzip | file>\n"
              << "  nanozip codes <file> [--format table|json|csv]\n"
              << "  nanozip tree <file>\n"
              << "  nanozip verify <file.nzip> [--password PW]\n"
              << "  nanozip bench <file>\n"
              << "  nanozip adaptive <file>\n"
              << "  nanozip serve [--port 8080] [--host 127.0.0.1] [--max-upload MB] [--block-size KB] [--threads N] [--home DIR] [--web-dir DIR] [--rate-limit N] [--trust-proxy] [--log info]\n"
              << "  nanozip --version | --help\n";
}

bool parse_u32(const std::string& s, uint32_t& out) {
    if (s.empty()) {
        return false;
    }
    char* end = nullptr;
    const unsigned long val = std::strtoul(s.c_str(), &end, 10);
    if (end == s.c_str() || *end != '\0') {
        return false;
    }
    out = static_cast<uint32_t>(val);
    return true;
}

bool parse_int(const std::string& s, int& out) {
    if (s.empty()) {
        return false;
    }
    char* end = nullptr;
    const long val = std::strtol(s.c_str(), &end, 10);
    if (end == s.c_str() || *end != '\0') {
        return false;
    }
    out = static_cast<int>(val);
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc == 1) {
        return nanozip::cli::run_interactive_menu();
    }

    const std::string cmd = argv[1];
    if (cmd == "--version" || cmd == "-v") {
        std::cout << "NanoZip " << nanozip::version() << '\n';
        return 0;
    }
    if (cmd == "--help" || cmd == "-h" || cmd == "help") {
        print_help();
        return 0;
    }

    if (cmd == "compress") {
        std::string input;
        std::string output;
        std::string algo = "huffman";
        uint32_t block_kb = 1024;
        uint32_t threads = 0;
        bool rle = false;
        bool metadata = true;
        std::string password;
        nanozip::KdfPreset kdf_preset = nanozip::KdfPreset::Interactive;

        for (int i = 2; i < argc; ++i) {
            const std::string arg = argv[i];
            if ((arg == "-o" || arg == "--output") && i + 1 < argc) {
                output = argv[++i];
            } else if (arg == "--algo" && i + 1 < argc) {
                algo = argv[++i];
            } else if (arg == "--block-size" && i + 1 < argc) {
                if (!parse_u32(argv[++i], block_kb)) {
                    std::cerr << "Invalid --block-size value\n";
                    return 2;
                }
            } else if (arg == "--threads" && i + 1 < argc) {
                if (!parse_u32(argv[++i], threads)) {
                    std::cerr << "Invalid --threads value\n";
                    return 2;
                }
            } else if (arg == "--rle") {
                rle = true;
            } else if (arg == "--metadata") {
                metadata = true;
            } else if (arg == "--no-metadata") {
                metadata = false;
            } else if ((arg == "--password" || arg == "-p") && i + 1 < argc) {
                password = argv[++i];
            } else if (arg == "--kdf" && i + 1 < argc) {
                const std::string k = argv[++i];
                if (k == "moderate") {
                    kdf_preset = nanozip::KdfPreset::Moderate;
                } else if (k == "interactive") {
                    kdf_preset = nanozip::KdfPreset::Interactive;
                } else {
                    std::cerr << "Invalid --kdf preset (expected interactive or moderate)\n";
                    return 2;
                }
            } else if (arg != "-" && !arg.empty() && arg[0] == '-') {
                std::cerr << "Unknown option for compress: " << arg << '\n';
                return 2;
            } else if (input.empty()) {
                input = arg;
            } else {
                std::cerr << "Unexpected positional argument: " << arg << '\n';
                return 2;
            }
        }
        if (input.empty()) {
            std::cerr << "Usage: nanozip compress <input|dir|-> [-o out]\n";
            nanozip::secure_zero(password);
            return 2;
        }
        const int rc = nanozip::cli::cmd_compress(input, output, algo, block_kb, threads, rle,
                                                  metadata, password, kdf_preset);
        nanozip::secure_zero(password);
        return rc;
    }

    if (cmd == "decompress") {
        std::string input;
        std::string output;
        uint32_t threads = 0;
        uint32_t max_mb = 0;
        std::string password;

        for (int i = 2; i < argc; ++i) {
            const std::string arg = argv[i];
            if ((arg == "-o" || arg == "--output") && i + 1 < argc) {
                output = argv[++i];
            } else if (arg == "--threads" && i + 1 < argc) {
                if (!parse_u32(argv[++i], threads)) {
                    std::cerr << "Invalid --threads value\n";
                    return 2;
                }
            } else if (arg == "--max-size" && i + 1 < argc) {
                if (!parse_u32(argv[++i], max_mb)) {
                    std::cerr << "Invalid --max-size value\n";
                    return 2;
                }
            } else if ((arg == "--password" || arg == "-p") && i + 1 < argc) {
                password = argv[++i];
            } else if (arg != "-" && !arg.empty() && arg[0] == '-') {
                std::cerr << "Unknown option for decompress: " << arg << '\n';
                return 2;
            } else if (input.empty()) {
                input = arg;
            } else {
                std::cerr << "Unexpected positional argument: " << arg << '\n';
                return 2;
            }
        }
        if (input.empty()) {
            std::cerr << "Usage: nanozip decompress <input.nzip|-> [-o out|-]\n";
            nanozip::secure_zero(password);
            return 2;
        }
        const int rc = nanozip::cli::cmd_decompress(input, output, threads, max_mb, password);
        nanozip::secure_zero(password);
        return rc;
    }

    if (cmd == "stats") {
        if (argc < 3) {
            std::cerr << "Usage: nanozip stats <input.nzip | input>\n";
            return 2;
        }
        return nanozip::cli::cmd_stats(argv[2]);
    }

    if (cmd == "codes") {
        std::string input;
        nanozip::cli::CodesFormat format = nanozip::cli::CodesFormat::Table;
        for (int i = 2; i < argc; ++i) {
            const std::string arg = argv[i];
            if (arg == "--format" && i + 1 < argc) {
                const std::string fmt = argv[++i];
                if (fmt == "table") {
                    format = nanozip::cli::CodesFormat::Table;
                } else if (fmt == "json") {
                    format = nanozip::cli::CodesFormat::Json;
                } else if (fmt == "csv") {
                    format = nanozip::cli::CodesFormat::Csv;
                } else {
                    std::cerr << "Unknown format: " << fmt << " (expected table, json, or csv)\n";
                    return 2;
                }
            } else if (!arg.empty() && arg[0] == '-') {
                std::cerr << "Unknown option for codes: " << arg << '\n';
                return 2;
            } else if (input.empty()) {
                input = arg;
            }
        }
        if (input.empty()) {
            std::cerr << "Usage: nanozip codes <input> [--format table|json|csv]\n";
            return 2;
        }
        return nanozip::cli::cmd_codes(input, format);
    }

    if (cmd == "tree") {
        if (argc < 3) {
            std::cerr << "Usage: nanozip tree <input>\n";
            return 2;
        }
        return nanozip::cli::cmd_tree(argv[2]);
    }

    if (cmd == "verify") {
        std::string input;
        std::string password;
        for (int i = 2; i < argc; ++i) {
            const std::string arg = argv[i];
            if ((arg == "--password" || arg == "-p") && i + 1 < argc) {
                password = argv[++i];
            } else if (!arg.empty() && arg[0] == '-' && arg != "-") {
                std::cerr << "Unknown option for verify: " << arg << '\n';
                nanozip::secure_zero(password);
                return 2;
            } else if (input.empty()) {
                input = arg;
            }
        }
        if (input.empty()) {
            std::cerr << "Usage: nanozip verify <input.nzip> [--password PW]\n";
            nanozip::secure_zero(password);
            return 2;
        }
        const int rc = nanozip::cli::cmd_verify(input, password);
        nanozip::secure_zero(password);
        return rc;
    }

    if (cmd == "bench") {
        if (argc < 3) {
            std::cerr << "Usage: nanozip bench <input>\n";
            return 2;
        }
        return nanozip::cli::cmd_bench(argv[2]);
    }

    if (cmd == "adaptive") {
        if (argc < 3) {
            std::cerr << "Usage: nanozip adaptive <input>\n";
            return 2;
        }
        return nanozip::cli::cmd_adaptive(argv[2]);
    }

    if (cmd == "list") {
        if (argc < 3) {
            std::cerr << "Usage: nanozip list <archive.nzar>\n";
            return 2;
        }
        return nanozip::cli::cmd_list(argv[2]);
    }

    if (cmd == "extract") {
        std::string input;
        std::string dest;
        std::string only;
        std::string conflict = "overwrite";
        for (int i = 2; i < argc; ++i) {
            const std::string arg = argv[i];
            if ((arg == "-o" || arg == "--output") && i + 1 < argc) {
                dest = argv[++i];
            } else if (arg == "--only" && i + 1 < argc) {
                only = argv[++i];
            } else if (arg == "--on-conflict" && i + 1 < argc) {
                conflict = argv[++i];
            } else if (!arg.empty() && arg[0] == '-') {
                std::cerr << "Unknown option for extract: " << arg << '\n';
                return 2;
            } else if (input.empty()) {
                input = arg;
            }
        }
        if (input.empty()) {
            std::cerr << "Usage: nanozip extract <archive.nzar> [-o dest_dir]\n";
            return 2;
        }
        return nanozip::cli::cmd_extract(input, dest, only, conflict);
    }

    if (cmd == "serve") {
        auto cfg = nanozip::server::ServerConfig::from_env();
        for (int i = 2; i < argc; ++i) {
            const std::string arg = argv[i];
            if (arg == "--port" && i + 1 < argc) {
                if (!parse_int(argv[++i], cfg.port)) {
                    std::cerr << "Invalid --port value\n";
                    return 2;
                }
            } else if (arg == "--host" && i + 1 < argc) {
                cfg.host = argv[++i];
            } else if (arg == "--max-upload" && i + 1 < argc) {
                uint32_t mb = 0;
                if (!parse_u32(argv[++i], mb)) {
                    std::cerr << "Invalid --max-upload value\n";
                    return 2;
                }
                cfg.max_upload_mb = mb;
            } else if (arg == "--block-size" && i + 1 < argc) {
                if (!parse_u32(argv[++i], cfg.block_kb)) {
                    std::cerr << "Invalid --block-size value\n";
                    return 2;
                }
            } else if (arg == "--threads" && i + 1 < argc) {
                if (!parse_u32(argv[++i], cfg.threads)) {
                    std::cerr << "Invalid --threads value\n";
                    return 2;
                }
            } else if (arg == "--home" && i + 1 < argc) {
                cfg.home_dir = argv[++i];
            } else if (arg == "--web-dir" && i + 1 < argc) {
                cfg.web_dir = nanozip::server::resolve_web_dir(argv[++i]);
            } else if (arg == "--rate-limit" && i + 1 < argc) {
                uint32_t rl = 0;
                if (!parse_u32(argv[++i], rl)) {
                    std::cerr << "Invalid --rate-limit value\n";
                    return 2;
                }
                cfg.rate_limit_per_min = rl;
            } else if (arg == "--trust-proxy") {
                cfg.trust_proxy = true;
            } else if (arg == "--log" && i + 1 < argc) {
                cfg.log_level = nanozip::server::parse_log_level(argv[++i]);
            } else {
                std::cerr << "Unknown option for serve: " << arg << '\n';
                return 2;
            }
        }
        return nanozip::cli::cmd_serve(cfg);
    }

    std::cerr << "Unknown command: " << cmd << "\nRun 'nanozip --help' for usage.\n";
    return 2;
}
