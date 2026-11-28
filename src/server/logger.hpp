#pragma once

#include "server/config.hpp"

#include <mutex>
#include <string>

namespace nanozip::server {

class Logger {
public:
    explicit Logger(LogLevel level = LogLevel::Info) : level_(level) {}

    void set_level(LogLevel level) noexcept { level_ = level; }
    [[nodiscard]] LogLevel level() const noexcept { return level_; }

    void log(LogLevel lvl, const std::string& component, const std::string& message);

    void debug(const std::string& component, const std::string& message) {
        log(LogLevel::Debug, component, message);
    }
    void info(const std::string& component, const std::string& message) {
        log(LogLevel::Info, component, message);
    }
    void warn(const std::string& component, const std::string& message) {
        log(LogLevel::Warn, component, message);
    }
    void error(const std::string& component, const std::string& message) {
        log(LogLevel::Error, component, message);
    }

private:
    LogLevel level_;
    std::mutex mutex_;
};

}  // namespace nanozip::server
