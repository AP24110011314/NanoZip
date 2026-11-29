#pragma once

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace nanozip::server {

struct HistoryEntry {
    std::string id;
    std::string time;
    std::string op;
    std::string name;
    uint64_t original_size = 0;
    uint64_t compressed_size = 0;
    double percent_saved = 0.0;
    double ratio = 0.0;
    std::string algo;
    double duration_ms = 0.0;
    std::string job_id;
};

class HistoryStore {
public:
    explicit HistoryStore(std::string home_dir);

    void append(const HistoryEntry& entry);
    [[nodiscard]] std::pair<std::vector<HistoryEntry>, std::size_t> list(std::size_t limit = 50,
                                                                         std::size_t offset = 0);
    [[nodiscard]] bool remove(const std::string& id);
    void clear();

private:
    [[nodiscard]] std::vector<HistoryEntry> load_all_unlocked() const;
    void rewrite_all_unlocked(const std::vector<HistoryEntry>& items) const;

    std::string file_path_;
    mutable std::mutex mutex_;
};

}  // namespace nanozip::server
