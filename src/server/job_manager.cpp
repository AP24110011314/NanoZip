#include "server/job_manager.hpp"

#include <algorithm>
#include <array>
#include <iomanip>
#include <random>
#include <sstream>
#include <system_error>

namespace nanozip::server {

namespace fs = std::filesystem;

namespace {

std::string generate_job_id_hex() {
    std::random_device rd;
    std::array<uint32_t, 4> words{};
    for (auto& w : words) {
        w = rd();
    }
    std::ostringstream oss;
    oss << std::hex << std::setfill('0');
    for (uint32_t w : words) {
        oss << std::setw(8) << w;
    }
    return oss.str();
}

void set_private_dir_perms(const fs::path& dir) {
    std::error_code ec;
    fs::permissions(dir, fs::perms::owner_all, fs::perm_options::replace, ec);
}

}  // namespace

const char* job_state_name(JobState state) noexcept {
    switch (state) {
        case JobState::Queued:
            return "queued";
        case JobState::Running:
            return "running";
        case JobState::Done:
            return "done";
        case JobState::Failed:
            return "failed";
        case JobState::Cancelled:
            return "cancelled";
    }
    return "unknown";
}

bool is_terminal_state(JobState state) noexcept {
    return state == JobState::Done || state == JobState::Failed || state == JobState::Cancelled;
}

JobManager::JobManager(std::string home_dir, std::size_t max_concurrent_jobs, uint32_t ttl_seconds,
                       Logger& logger, HistoryStore* history)
    : home_dir_(std::move(home_dir)),
      tmp_root_(fs::path(home_dir_) / "tmp"),
      max_concurrent_jobs_(std::max<std::size_t>(1, max_concurrent_jobs)),
      ttl_seconds_(ttl_seconds),
      logger_(logger),
      history_(history),
      pool_(std::make_unique<ThreadPool>(std::max<std::size_t>(2, max_concurrent_jobs_))) {}

JobManager::~JobManager() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto& kv : jobs_) {
            kv.second->cancel_flag.store(true, std::memory_order_relaxed);
        }
        cv_.notify_all();
    }
    pool_.reset();

    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& kv : jobs_) {
        remove_dir_quiet(kv.second->snap.job_dir);
    }
}

void JobManager::startup_sweep() {
    std::error_code ec;
    fs::create_directories(home_dir_, ec);
    set_private_dir_perms(home_dir_);

    if (fs::exists(tmp_root_, ec)) {
        for (const auto& entry : fs::directory_iterator(tmp_root_, ec)) {
            std::error_code rm_ec;
            fs::remove_all(entry.path(), rm_ec);
        }
    } else {
        fs::create_directories(tmp_root_, ec);
    }
    set_private_dir_perms(tmp_root_);
    logger_.info("jobs", "Initialized temp workspace at " + tmp_root_.string());
}

void JobManager::remove_dir_quiet(const std::string& dir_path) {
    if (dir_path.empty()) {
        return;
    }
    std::error_code ec;
    fs::remove_all(dir_path, ec);
}

void JobManager::cleanup_expired() {
    const auto now = std::chrono::steady_clock::now();
    std::vector<std::string> to_erase;
    std::vector<std::string> dirs_to_remove;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& kv : jobs_) {
            const auto& snap = kv.second->snap;
            if (is_terminal_state(snap.state)) {
                const auto age =
                    std::chrono::duration_cast<std::chrono::seconds>(now - snap.finished_at)
                        .count();
                if (age >= static_cast<int64_t>(ttl_seconds_)) {
                    to_erase.push_back(kv.first);
                    dirs_to_remove.push_back(snap.job_dir);
                }
            }
        }
        for (const auto& id : to_erase) {
            jobs_.erase(id);
        }
    }

    for (const auto& dir : dirs_to_remove) {
        remove_dir_quiet(dir);
    }
}

Result<std::pair<std::string, fs::path>> JobManager::allocate_job_dir() {
    std::error_code ec;
    fs::create_directories(tmp_root_, ec);
    if (ec) {
        return Result<std::pair<std::string, fs::path>>::failure(
            ErrorCode::WriteError, "Cannot create temp directory: " + ec.message());
    }
    set_private_dir_perms(tmp_root_);

    const std::string id = generate_job_id_hex();
    const fs::path job_dir = tmp_root_ / id;
    fs::create_directories(job_dir, ec);
    if (ec) {
        return Result<std::pair<std::string, fs::path>>::failure(
            ErrorCode::WriteError, "Cannot create job directory: " + ec.message());
    }
    set_private_dir_perms(job_dir);
    return Result<std::pair<std::string, fs::path>>::success({id, job_dir});
}

void JobManager::update_progress(const std::string& job_id, double progress, Stage stage) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = jobs_.find(job_id);
    if (it == jobs_.end() || is_terminal_state(it->second->snap.state)) {
        return;
    }
    it->second->snap.state = JobState::Running;
    it->second->snap.progress = progress;
    it->second->snap.stage = stage_name(stage);
    ++it->second->snap.version;
    cv_.notify_all();
}

void JobManager::finish_job(const std::string& job_id, JobState final_state, const Stats* stats,
                            const Error* err) {
    std::string dir_to_clean;
    HistoryEntry hist_entry;
    bool record_history = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = jobs_.find(job_id);
        if (it == jobs_.end()) {
            return;
        }
        auto& snap = it->second->snap;
        if (snap.state == JobState::Cancelled && final_state != JobState::Cancelled) {
            final_state = JobState::Cancelled;
        }
        snap.state = final_state;
        snap.finished_at = std::chrono::steady_clock::now();
        if (final_state == JobState::Done) {
            snap.progress = 100.0;
            snap.stage = "done";
            if (stats != nullptr) {
                snap.stats = *stats;
                if (history_ != nullptr) {
                    record_history = true;
                    hist_entry.op = snap.type;
                    hist_entry.name =
                        snap.stats.has_metadata && !snap.stats.filename.empty()
                            ? snap.stats.filename
                            : snap.download_name;
                    hist_entry.original_size = snap.stats.original_size;
                    hist_entry.compressed_size = snap.stats.compressed_size;
                    hist_entry.percent_saved = snap.stats.percent_saved;
                    hist_entry.ratio = snap.stats.ratio;
                    hist_entry.algo =
                        Stats::algo_name(snap.stats.algo, snap.stats.stored_fallback);
                    hist_entry.duration_ms = snap.stats.duration_ms;
                    hist_entry.job_id = snap.id;
                }
            }
        } else {
            if (err != nullptr) {
                snap.error = *err;
            }
            dir_to_clean = snap.job_dir;
            snap.result_path.clear();
        }
        ++snap.version;
        cv_.notify_all();
    }

    if (record_history) {
        history_->append(hist_entry);
    }
    if (!dir_to_clean.empty()) {
        remove_dir_quiet(dir_to_clean);
    }
}

void JobManager::enqueue_compress(std::string job_id, fs::path job_dir, std::string input_path,
                                  std::string output_path, std::string download_name,
                                  CompressOptions options) {
    auto entry = std::make_shared<JobEntry>();
    entry->snap.id = job_id;
    entry->snap.type = "compress";
    entry->snap.state = JobState::Queued;
    entry->snap.progress = 0.0;
    entry->snap.stage = "analyzing";
    entry->snap.job_dir = job_dir.string();
    entry->snap.result_path = output_path;
    entry->snap.download_name = std::move(download_name);
    entry->snap.created_at = std::chrono::steady_clock::now();

    {
        std::lock_guard<std::mutex> lock(mutex_);
        jobs_[job_id] = entry;
    }

    pool_->submit([this, entry, job_id, input_path = std::move(input_path),
                   output_path = std::move(output_path), options = std::move(options)]() mutable {
        if (entry->cancel_flag.load(std::memory_order_relaxed)) {
            secure_zero(options.password);
            const Error err{ErrorCode::Cancelled, "Job cancelled before starting", ""};
            finish_job(job_id, JobState::Cancelled, nullptr, &err);
            return;
        }

        update_progress(job_id, 1.0, Stage::Analyzing);

        options.cancel = &entry->cancel_flag;
        options.on_progress = [this, &job_id](double pct, Stage st) {
            update_progress(job_id, pct, st);
        };

        const auto res = Container::compress_file(input_path, output_path, options);
        secure_zero(options.password);

        // Remove raw uploaded input immediately; keep only result file until TTL.
        std::error_code rm_ec;
        fs::remove(input_path, rm_ec);

        if (!res.ok()) {
            const JobState st = (res.error().code == ErrorCode::Cancelled) ? JobState::Cancelled
                                                                           : JobState::Failed;
            logger_.warn("jobs", "Job " + job_id + " ended with " + error_name(res.error().code));
            finish_job(job_id, st, nullptr, &res.error());
            return;
        }

        logger_.info("jobs", "Job " + job_id + " compress complete");
        finish_job(job_id, JobState::Done, &res.value(), nullptr);
    });
}

void JobManager::enqueue_decompress(std::string job_id, fs::path job_dir, std::string input_path,
                                    std::string output_path, std::string download_name,
                                    DecompressOptions options) {
    auto entry = std::make_shared<JobEntry>();
    entry->snap.id = job_id;
    entry->snap.type = "decompress";
    entry->snap.state = JobState::Queued;
    entry->snap.progress = 0.0;
    entry->snap.stage = "verifying";
    entry->snap.job_dir = job_dir.string();
    entry->snap.result_path = output_path;
    entry->snap.download_name = std::move(download_name);
    entry->snap.created_at = std::chrono::steady_clock::now();

    {
        std::lock_guard<std::mutex> lock(mutex_);
        jobs_[job_id] = entry;
    }

    pool_->submit([this, entry, job_id, input_path = std::move(input_path),
                   output_path = std::move(output_path), options = std::move(options)]() mutable {
        if (entry->cancel_flag.load(std::memory_order_relaxed)) {
            secure_zero(options.password);
            const Error err{ErrorCode::Cancelled, "Job cancelled before starting", ""};
            finish_job(job_id, JobState::Cancelled, nullptr, &err);
            return;
        }

        update_progress(job_id, 1.0, Stage::Verifying);

        options.cancel = &entry->cancel_flag;
        options.on_progress = [this, &job_id](double pct, Stage st) {
            update_progress(job_id, pct, st);
        };

        const auto res = Container::decompress_file(input_path, output_path, options);
        secure_zero(options.password);

        std::error_code rm_ec;
        fs::remove(input_path, rm_ec);

        if (!res.ok()) {
            const JobState st = (res.error().code == ErrorCode::Cancelled) ? JobState::Cancelled
                                                                           : JobState::Failed;
            logger_.warn("jobs", "Job " + job_id + " ended with " + error_name(res.error().code));
            finish_job(job_id, st, nullptr, &res.error());
            return;
        }

        logger_.info("jobs", "Job " + job_id + " decompress complete");
        finish_job(job_id, JobState::Done, &res.value(), nullptr);
    });
}

void JobManager::enqueue_archive(std::string job_id, fs::path job_dir,
                                 std::vector<ArchiveInput> inputs, std::string output_path,
                                 std::string download_name, CompressOptions options) {
    auto entry = std::make_shared<JobEntry>();
    entry->snap.id = job_id;
    entry->snap.type = "archive";
    entry->snap.state = JobState::Queued;
    entry->snap.progress = 0.0;
    entry->snap.stage = "encoding";
    entry->snap.job_dir = job_dir.string();
    entry->snap.result_path = output_path;
    entry->snap.download_name = std::move(download_name);
    entry->snap.created_at = std::chrono::steady_clock::now();

    {
        std::lock_guard<std::mutex> lock(mutex_);
        jobs_[job_id] = entry;
    }

    pool_->submit([this, entry, job_id, inputs = std::move(inputs),
                   output_path = std::move(output_path), options = std::move(options)]() mutable {
        if (entry->cancel_flag.load(std::memory_order_relaxed)) {
            const Error err{ErrorCode::Cancelled, "Job cancelled before starting", ""};
            finish_job(job_id, JobState::Cancelled, nullptr, &err);
            return;
        }

        update_progress(job_id, 20.0, Stage::Encoding);
        const auto res = Archive::create_from_inputs(inputs, output_path, options);

        for (const auto& inp : inputs) {
            std::error_code rm_ec;
            fs::remove(inp.source_path, rm_ec);
        }

        if (!res.ok()) {
            logger_.warn("jobs", "Archive job " + job_id + " failed: " + res.error().message);
            finish_job(job_id, JobState::Failed, nullptr, &res.error());
            return;
        }

        Stats s;
        s.original_size = res.value().total_original_size;
        s.compressed_size = res.value().archive_size;
        s.block_count = res.value().entry_count;
        s.algo = static_cast<uint8_t>(options.algo);
        s.duration_ms = res.value().duration_ms;
        s.filename = entry->snap.download_name;
        s.has_metadata = true;
        s.finalize_derived();

        logger_.info("jobs", "Job " + job_id + " archive complete");
        finish_job(job_id, JobState::Done, &s, nullptr);
    });
}

bool JobManager::get_job(const std::string& job_id, JobSnapshot& out) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = jobs_.find(job_id);
    if (it == jobs_.end()) {
        return false;
    }
    out = it->second->snap;
    return true;
}

bool JobManager::wait_for_update(const std::string& job_id, uint64_t known_version,
                                 std::chrono::milliseconds timeout, JobSnapshot& out) {
    std::unique_lock<std::mutex> lock(mutex_);
    auto it = jobs_.find(job_id);
    if (it == jobs_.end()) {
        return false;
    }
    cv_.wait_for(lock, timeout, [&]() {
        auto cur = jobs_.find(job_id);
        return cur == jobs_.end() || cur->second->snap.version != known_version ||
               is_terminal_state(cur->second->snap.state);
    });
    it = jobs_.find(job_id);
    if (it == jobs_.end()) {
        return false;
    }
    out = it->second->snap;
    return true;
}

Result<void> JobManager::cancel_job(const std::string& job_id) {
    std::string dir_to_clean;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = jobs_.find(job_id);
        if (it == jobs_.end()) {
            return Result<void>::failure(ErrorCode::FileNotFound, "Job not found");
        }
        auto& entry = it->second;
        entry->cancel_flag.store(true, std::memory_order_relaxed);
        if (entry->snap.state == JobState::Queued) {
            entry->snap.state = JobState::Cancelled;
            entry->snap.finished_at = std::chrono::steady_clock::now();
            entry->snap.error = Error{ErrorCode::Cancelled, "Job cancelled", ""};
            ++entry->snap.version;
            dir_to_clean = entry->snap.job_dir;
            entry->snap.result_path.clear();
            cv_.notify_all();
        } else if (entry->snap.state == JobState::Done || entry->snap.state == JobState::Failed) {
            dir_to_clean = entry->snap.job_dir;
            entry->snap.result_path.clear();
        }
    }

    if (!dir_to_clean.empty()) {
        remove_dir_quiet(dir_to_clean);
    }
    return Result<void>::success();
}

std::size_t JobManager::active_job_count() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::size_t count = 0;
    for (const auto& kv : jobs_) {
        if (!is_terminal_state(kv.second->snap.state)) {
            ++count;
        }
    }
    return count;
}

}  // namespace nanozip::server
