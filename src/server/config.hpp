#pragma once

#include "nanozip/errors.hpp"

#include <cstdint>
#include <string>

namespace nanozip::server {

enum class LogLevel {
    Debug = 0,
    Info = 1,
    Warn = 2,
    Error = 3
};

[[nodiscard]] LogLevel parse_log_level(const std::string& level_str);
[[nodiscard]] const char* log_level_name(LogLevel level) noexcept;

struct ServerConfig {
    std::string host = "127.0.0.1";
    int port = 8080;  // 0 = ephemeral (tests)
    uint64_t max_upload_mb = 512;
    uint32_t block_kb = 1024;
    uint32_t threads = 0;  // 0 = auto
    std::string home_dir;
    std::string web_dir;
    LogLevel log_level = LogLevel::Info;
    std::size_t max_concurrent_jobs = 4;
    std::size_t rate_limit_per_min = 30;
    uint32_t job_ttl_seconds = 1800;
    bool trust_proxy = false;

    [[nodiscard]] static ServerConfig from_env();
    [[nodiscard]] Error validate() const;
    [[nodiscard]] uint64_t max_upload_bytes() const noexcept {
        return max_upload_mb * 1024ULL * 1024ULL;
    }
};

[[nodiscard]] std::string default_home_dir();
[[nodiscard]] std::string resolve_web_dir(const std::string& explicit_dir = "");

}  // namespace nanozip::server
