#include "server/history.hpp"

#include "json.hpp"
#include "nanozip/container.hpp"

#include <algorithm>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <random>
#include <sstream>

namespace nanozip::server {

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace {

std::string iso_utc_now() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t t = std::chrono::system_clock::to_time_t(now);
    std::tm utc_tm{};
    gmtime_r(&t, &utc_tm);
    std::ostringstream oss;
    oss << std::put_time(&utc_tm, "%Y-%m-%dT%H:%M:%SZ");
    return oss.str();
}

std::string random_hex_id() {
    std::random_device rd;
    std::ostringstream oss;
    oss << std::hex << std::setfill('0');
    for (int i = 0; i < 2; ++i) {
        oss << std::setw(8) << rd();
    }
    return oss.str();
}

}  // namespace

HistoryStore::HistoryStore(std::string home_dir)
    : file_path_((fs::path(home_dir) / "history.jsonl").string()) {}

std::vector<HistoryEntry> HistoryStore::load_all_unlocked() const {
    std::vector<HistoryEntry> items;
    std::ifstream in(file_path_);
    if (!in.is_open()) {
        return items;
    }
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty()) {
            continue;
        }
        try {
            const auto j = json::parse(line);
            HistoryEntry e;
            e.id = j.value("id", "");
            e.time = j.value("time", "");
            e.op = j.value("op", "compress");
            e.name = j.value("name", "");
            e.original_size = j.value("originalSize", uint64_t{0});
            e.compressed_size = j.value("compressedSize", uint64_t{0});
            e.percent_saved = j.value("percentSaved", 0.0);
            e.ratio = j.value("ratio", 0.0);
            e.algo = j.value("algo", "");
            e.duration_ms = j.value("durationMs", 0.0);
            e.job_id = j.value("jobId", "");
            if (!e.id.empty()) {
                items.push_back(std::move(e));
            }
        } catch (...) {
            // Skip corrupted lines gracefully
        }
    }
    return items;
}

void HistoryStore::rewrite_all_unlocked(const std::vector<HistoryEntry>& items) const {
    std::error_code ec;
    fs::create_directories(fs::path(file_path_).parent_path(), ec);
    const std::string tmp = file_path_ + ".tmp";
    {
        std::ofstream out(tmp, std::ios::trunc);
        if (!out.is_open()) {
            return;
        }
        for (const auto& e : items) {
            const json j{{"id", e.id},
                         {"time", e.time},
                         {"op", e.op},
                         {"name", e.name},
                         {"originalSize", e.original_size},
                         {"compressedSize", e.compressed_size},
                         {"percentSaved", e.percent_saved},
                         {"ratio", e.ratio},
                         {"algo", e.algo},
                         {"durationMs", e.duration_ms},
                         {"jobId", e.job_id}};
            out << j.dump() << '\n';
        }
    }
    fs::rename(tmp, file_path_, ec);
}

void HistoryStore::append(const HistoryEntry& entry) {
    HistoryEntry e = entry;
    if (e.id.empty()) {
        e.id = random_hex_id();
    }
    if (e.time.empty()) {
        e.time = iso_utc_now();
    }
    e.name = Container::sanitize_filename(e.name);

    std::lock_guard<std::mutex> lock(mutex_);
    std::error_code ec;
    fs::create_directories(fs::path(file_path_).parent_path(), ec);
    std::ofstream out(file_path_, std::ios::app);
    if (!out.is_open()) {
        return;
    }
    const json j{{"id", e.id},
                 {"time", e.time},
                 {"op", e.op},
                 {"name", e.name},
                 {"originalSize", e.original_size},
                 {"compressedSize", e.compressed_size},
                 {"percentSaved", e.percent_saved},
                 {"ratio", e.ratio},
                 {"algo", e.algo},
                 {"durationMs", e.duration_ms},
                 {"jobId", e.job_id}};
    out << j.dump() << '\n';
}

std::pair<std::vector<HistoryEntry>, std::size_t> HistoryStore::list(std::size_t limit,
                                                                     std::size_t offset) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto all = load_all_unlocked();
    std::reverse(all.begin(), all.end());  // newest first
    const std::size_t total = all.size();
    if (offset >= total) {
        return {{}, total};
    }
    const std::size_t end = std::min(total, offset + limit);
    std::vector<HistoryEntry> page(all.begin() + static_cast<std::ptrdiff_t>(offset),
                                   all.begin() + static_cast<std::ptrdiff_t>(end));
    return {std::move(page), total};
}

bool HistoryStore::remove(const std::string& id) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto all = load_all_unlocked();
    const auto old_sz = all.size();
    all.erase(std::remove_if(all.begin(), all.end(),
                             [&id](const HistoryEntry& e) { return e.id == id; }),
              all.end());
    if (all.size() == old_sz) {
        return false;
    }
    rewrite_all_unlocked(all);
    return true;
}

void HistoryStore::clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    std::error_code ec;
    fs::remove(file_path_, ec);
}

}  // namespace nanozip::server
