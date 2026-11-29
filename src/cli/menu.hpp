#pragma once

#include "cli/tree_printer.hpp"
#include "nanozip/crypto.hpp"
#include "nanozip/errors.hpp"
#include "nanozip/stats.hpp"
#include "server/config.hpp"

#include <ostream>
#include <string>

namespace nanozip::cli {

[[nodiscard]] int exit_code_for(ErrorCode code) noexcept;
void print_error(std::ostream& err_out, const Error& err);
void print_stats(std::ostream& out, const Stats& stats, bool is_decompress = false);

[[nodiscard]] int cmd_compress(const std::string& input_path, const std::string& output_path,
                               const std::string& algo_str, uint32_t block_kb,
                               uint32_t threads, bool rle, bool metadata,
                               const std::string& password = "",
                               KdfPreset kdf_preset = KdfPreset::Interactive);
[[nodiscard]] int cmd_decompress(const std::string& input_path, const std::string& output_path,
                                 uint32_t threads, uint64_t max_output_mb,
                                 const std::string& password = "");
[[nodiscard]] int cmd_list(const std::string& nzar_path);
[[nodiscard]] int cmd_extract(const std::string& nzar_path, const std::string& dest_dir,
                              const std::string& only_path, const std::string& conflict_policy);
[[nodiscard]] int cmd_stats(const std::string& path);
[[nodiscard]] int cmd_codes(const std::string& input_path, CodesFormat format);
[[nodiscard]] int cmd_tree(const std::string& input_path);
[[nodiscard]] int cmd_verify(const std::string& nzip_path, const std::string& password = "");
[[nodiscard]] int cmd_adaptive(const std::string& input_path);
[[nodiscard]] int cmd_bench(const std::string& path);
[[nodiscard]] int cmd_serve(const nanozip::server::ServerConfig& config);

[[nodiscard]] int run_interactive_menu();

}  // namespace nanozip::cli
