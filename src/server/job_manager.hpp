#pragma once

#include "nanozip/archive.hpp"
#include "nanozip/container.hpp"
#include "nanozip/errors.hpp"
#include "nanozip/stats.hpp"
#include "nanozip/thread_pool.hpp"
#include "server/history.hpp"
#include "server/logger.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

namespace nanozip::server {

enum class JobState {
    Queued,
    Running,
    Done,
    Failed,
    Cancelled
};

[[nodiscard]] const char* job_state_name(JobState state) noexcept;
[[nodiscard]] bool is_terminal_state(JobState state) noexcept;

struct JobSnapshot {
    std::string id;
    std::string type;  // "compress" or "decompress"
    JobState state = JobState::Queued;
    double progress = 0.0;
    std::string stage = "analyzing";
    uint64_t version = 0;

    std::string job_dir;
    std::string result_path;
    std::string download_name;
    Stats stats;
    Error error;
    std::chrono::steady_clock::time_point created_at;
    std::chrono::steady_clock::time_point finished_at;
};

class JobManager {
public:
    JobManager(std::string home_dir, std::size_t max_concurrent_jobs, uint32_t ttl_seconds,
               Logger& logger, HistoryStore* history = nullptr);
    ~JobManager();

    JobManager(const JobManager&) = delete;
    JobManager& operator=(const JobManager&) = delete;

    void startup_sweep();
    void cleanup_expired();

    // Allocates a unique 128-bit hex job id and 0700 temp directory under <home>/tmp/<jobId>.
    [[nodiscard]] Result<std::pair<std::string, std::filesystem::path>> allocate_job_dir();

    void enqueue_compress(std::string job_id, std::filesystem::path job_dir,
                          std::string input_path, std::string output_path,
                          std::string download_name, CompressOptions options);

    void enqueue_decompress(std::string job_id, std::filesystem::path job_dir,
                            std::string input_path, std::string output_path,
                            std::string download_name, DecompressOptions options);

    void enqueue_archive(std::string job_id, std::filesystem::path job_dir,
                         std::vector<ArchiveInput> inputs, std::string output_path,
                         std::string download_name, CompressOptions options);

    [[nodiscard]] bool get_job(const std::string& job_id, JobSnapshot& out) const;
    [[nodiscard]] bool wait_for_update(const std::string& job_id, uint64_t known_version,
                                       std::chrono::milliseconds timeout, JobSnapshot& out);
    [[nodiscard]] Result<void> cancel_job(const std::string& job_id);

    [[nodiscard]] std::size_t active_job_count() const;
    [[nodiscard]] std::size_t max_concurrent_jobs() const noexcept { return max_concurrent_jobs_; }

    static constexpr std::size_t kMaxStoredJobs = 1024;

private:
    struct JobEntry {
        JobSnapshot snap;
        std::atomic<bool> cancel_flag{false};
    };

    void update_progress(const std::string& job_id, double progress, Stage stage);
    void finish_job(const std::string& job_id, JobState final_state, const Stats* stats,
                    const Error* err);
    void remove_dir_quiet(const std::string& dir_path);

    std::string home_dir_;
    std::filesystem::path tmp_root_;
    std::size_t max_concurrent_jobs_;
    uint32_t ttl_seconds_;
    Logger& logger_;
    HistoryStore* history_ = nullptr;
    std::unique_ptr<ThreadPool> pool_;

    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::unordered_map<std::string, std::shared_ptr<JobEntry>> jobs_;
};

}  // namespace nanozip::server
