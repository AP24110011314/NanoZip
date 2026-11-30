#include "server/config.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>

namespace nanozip::server {

namespace fs = std::filesystem;

namespace {

std::string to_lower(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

bool env_u64(const char* name, uint64_t& out) {
    const char* val = std::getenv(name);
    if (val == nullptr || *val == '\0') {
        return false;
    }
    char* end = nullptr;
    const unsigned long long parsed = std::strtoull(val, &end, 10);
    if (end == val || *end != '\0') {
        return false;
    }
    out = static_cast<uint64_t>(parsed);
    return true;
}

bool env_bool(const char* name, bool& out) {
    const char* val = std::getenv(name);
    if (val == nullptr || *val == '\0') {
        return false;
    }
    const std::string low = to_lower(val);
    if (low == "1" || low == "true" || low == "yes" || low == "on") {
        out = true;
        return true;
    }
    if (low == "0" || low == "false" || low == "no" || low == "off") {
        out = false;
        return true;
    }
    return false;
}

}  // namespace

LogLevel parse_log_level(const std::string& level_str) {
    const std::string low = to_lower(level_str);
    if (low == "debug") {
        return LogLevel::Debug;
    }
    if (low == "warn" || low == "warning") {
        return LogLevel::Warn;
    }
    if (low == "error") {
        return LogLevel::Error;
    }
    return LogLevel::Info;
}

const char* log_level_name(LogLevel level) noexcept {
    switch (level) {
        case LogLevel::Debug:
            return "DEBUG";
        case LogLevel::Info:
            return "INFO";
        case LogLevel::Warn:
            return "WARN";
        case LogLevel::Error:
            return "ERROR";
    }
    return "INFO";
}

std::string default_home_dir() {
    const char* env_home = std::getenv("NANOZIP_HOME");
    if (env_home != nullptr && *env_home != '\0') {
        return std::string(env_home);
    }
    const char* user_home = std::getenv("HOME");
    if (user_home != nullptr && *user_home != '\0') {
        return (fs::path(user_home) / ".nanozip").string();
    }
    return (fs::temp_directory_path() / "nanozip_home").string();
}

std::string resolve_web_dir(const std::string& explicit_dir) {
    std::error_code ec;
    if (!explicit_dir.empty() && fs::exists(explicit_dir, ec) &&
        fs::is_directory(explicit_dir, ec)) {
        return fs::weakly_canonical(explicit_dir, ec).string();
    }
    const std::string candidates[] = {
        "web",
        "../web",
#ifdef NANOZIP_SOURCE_DIR
        std::string(NANOZIP_SOURCE_DIR) + "/web",
#endif
    };
    for (const auto& c : candidates) {
        if (fs::exists(c, ec) && fs::is_directory(c, ec) &&
            fs::exists(fs::path(c) / "index.html", ec)) {
            return fs::weakly_canonical(c, ec).string();
        }
    }
    return "web";
}

ServerConfig ServerConfig::from_env() {
    ServerConfig cfg;
    if (const char* h = std::getenv("NANOZIP_HOST"); h != nullptr && *h != '\0') {
        cfg.host = h;
    }
    uint64_t val = 0;
    if (env_u64("NANOZIP_PORT", val)) {
        cfg.port = static_cast<int>(val);
    }
    if (env_u64("NANOZIP_MAX_UPLOAD_MB", val) && val > 0) {
        cfg.max_upload_mb = val;
    }
    if (env_u64("NANOZIP_BLOCK_KB", val) && val >= 64 && val <= 16384) {
        cfg.block_kb = static_cast<uint32_t>(val);
    }
    if (env_u64("NANOZIP_THREADS", val)) {
        cfg.threads = static_cast<uint32_t>(val);
    }
    if (env_u64("NANOZIP_RATE_LIMIT", val)) {
        cfg.rate_limit_per_min = static_cast<std::size_t>(val);
    }
    bool trust = false;
    if (env_bool("NANOZIP_TRUST_PROXY", trust)) {
        cfg.trust_proxy = trust;
    }
    if (const char* lvl = std::getenv("NANOZIP_LOG"); lvl != nullptr && *lvl != '\0') {
        cfg.log_level = parse_log_level(lvl);
    }
    cfg.home_dir = default_home_dir();
    cfg.web_dir = resolve_web_dir();
    return cfg;
}

Error ServerConfig::validate() const {
    if (port == 5000 || port == 7000) {
        return Error{ErrorCode::PortReserved,
                     "Port " + std::to_string(port) + " is reserved by macOS AirPlay Receiver",
                     "Use port 8080 (default) or another free port."};
    }
    if (port < 0 || port > 65535) {
        return Error{ErrorCode::PortReserved, "Port must be between 0 and 65535", ""};
    }
    if (max_upload_mb == 0 || max_upload_mb > 16384) {
        return Error{ErrorCode::SizeLimit, "max-upload must be between 1 and 16384 MB", ""};
    }
    if (block_kb < 64 || block_kb > 16384) {
        return Error{ErrorCode::SizeLimit, "block-size must be between 64 and 16384 KiB", ""};
    }
    return Error{};
}

}  // namespace nanozip::server
