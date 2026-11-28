#include "server/logger.hpp"

#include <chrono>
#include <ctime>
#include <iomanip>
#include <iostream>
#include <sstream>

namespace nanozip::server {

void Logger::log(LogLevel lvl, const std::string& component, const std::string& message) {
    if (static_cast<int>(lvl) < static_cast<int>(level_)) {
        return;
    }

    const auto now = std::chrono::system_clock::now();
    const std::time_t t = std::chrono::system_clock::to_time_t(now);
    std::tm utc_tm{};
    gmtime_r(&t, &utc_tm);

    std::ostringstream oss;
    oss << std::put_time(&utc_tm, "%Y-%m-%dT%H:%M:%SZ") << " [" << log_level_name(lvl) << "] ["
        << component << "] " << message << '\n';

    std::lock_guard<std::mutex> lock(mutex_);
    std::cerr << oss.str() << std::flush;
}

}  // namespace nanozip::server
