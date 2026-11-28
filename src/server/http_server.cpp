#include "server/http_server.hpp"

#include "json.hpp"
#include "nanozip/analyzer.hpp"
#include "nanozip/canonical.hpp"
#include "nanozip/container.hpp"
#include "nanozip/huffman.hpp"
#include "nanozip/nanozip.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <sys/socket.h>

namespace nanozip::server {

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace {

int http_status_for_error(ErrorCode code) noexcept {
    switch (code) {
        case ErrorCode::Ok:
            return 200;
        case ErrorCode::FileNotFound:
            return 404;
        case ErrorCode::EmptyInput:
        case ErrorCode::ReadError:
        case ErrorCode::WriteError:
            return 500;
        case ErrorCode::BadMagic:
        case ErrorCode::UnsupportedVersion:
        case ErrorCode::HeaderCorrupt:
        case ErrorCode::DataCorrupt:
        case ErrorCode::Truncated:
        case ErrorCode::SizeLimit:
        case ErrorCode::UnsupportedType:
        case ErrorCode::BadPassword:
            return 422;
        case ErrorCode::PortReserved:
            return 400;
        case ErrorCode::UploadTooLarge:
            return 413;
        case ErrorCode::Cancelled:
            return 409;
    }
    return 500;
}

void send_error_json(httplib::Response& res, int status, ErrorCode code, const std::string& message,
                     const std::string& hint = "") {
    json payload = {{"error",
                     {{"code", static_cast<int>(code)},
                      {"name", error_name(code)},
                      {"message", message},
                      {"hint", hint}}}};
    res.status = status;
    res.set_content(payload.dump(), "application/json");
}

void send_json(httplib::Response& res, int status, const json& j) {
    res.status = status;
    res.set_content(j.dump(), "application/json");
}

std::string mime_type_for(const fs::path& p) {
    const std::string ext = p.extension().string();
    if (ext == ".html" || ext == ".htm") {
        return "text/html; charset=utf-8";
    }
    if (ext == ".css") {
        return "text/css; charset=utf-8";
    }
    if (ext == ".js" || ext == ".mjs") {
        return "application/javascript; charset=utf-8";
    }
    if (ext == ".svg") {
        return "image/svg+xml";
    }
    if (ext == ".png") {
        return "image/png";
    }
    if (ext == ".json") {
        return "application/json; charset=utf-8";
    }
    return "application/octet-stream";
}

std::string percent_encode_rfc5987(const std::string& s) {
    std::ostringstream oss;
    oss << std::uppercase << std::hex;
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            oss << static_cast<char>(c);
        } else {
            oss << '%' << std::setw(2) << std::setfill('0') << static_cast<int>(c);
        }
    }
    return oss.str();
}

std::string ascii_fallback_name(const std::string& s) {
    std::string out;
    for (unsigned char c : s) {
        if (c >= 0x20 && c < 0x7F && c != '"' && c != '\\' && c != ';') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('_');
        }
    }
    return out.empty() ? "output.bin" : out;
}

std::string strip_nzip_ext(const std::string& name) {
    const std::string clean = Container::sanitize_filename(name);
    const std::string suffix = ".nzip";
    if (clean.size() > suffix.size() &&
        clean.compare(clean.size() - suffix.size(), suffix.size(), suffix) == 0) {
        return clean.substr(0, clean.size() - suffix.size());
    }
    return clean.empty() ? "restored.bin" : (clean + ".out");
}

std::string make_nzip_name(const std::string& name) {
    const std::string clean = Container::sanitize_filename(name);
    if (clean.empty()) {
        return "output.nzip";
    }
    const std::string suffix = ".nzip";
    if (clean.size() >= suffix.size() &&
        clean.compare(clean.size() - suffix.size(), suffix.size(), suffix) == 0) {
        return clean;
    }
    return clean + ".nzip";
}

bool parse_bool_field(const std::string& v) {
    return v == "true" || v == "1" || v == "on" || v == "yes";
}

json stats_to_json(const Stats& s) {
    std::ostringstream crc_oss;
    crc_oss << std::hex << std::setw(8) << std::setfill('0') << s.orig_crc32;
    return json{{"originalSize", s.original_size},
                {"compressedSize", s.compressed_size},
                {"spaceSaved", s.space_saved},
                {"percentSaved", s.percent_saved},
                {"ratio", s.ratio},
                {"bitsPerByte", s.bits_per_byte},
                {"algo", Stats::algo_name(s.algo, s.stored_fallback)},
                {"storedFallback", s.stored_fallback},
                {"blocks", s.block_count},
                {"entropy", s.entropy},
                {"avgCodeLength", s.avg_code_length},
                {"efficiency", s.efficiency},
                {"crc", crc_oss.str()},
                {"durationMs", s.duration_ms},
                {"throughputMBps", s.throughput_mbps}};
}

std::string extract_authority_from_origin(const std::string& origin) {
    const std::size_t scheme_pos = origin.find("://");
    if (scheme_pos == std::string::npos) {
        return origin;
    }
    std::string rest = origin.substr(scheme_pos + 3);
    const std::size_t slash = rest.find('/');
    if (slash != std::string::npos) {
        rest.resize(slash);
    }
    return rest;
}

}  // namespace

HttpServer::HttpServer(ServerConfig config)
    : config_(std::move(config)), logger_(config_.log_level) {
    if (config_.home_dir.empty()) {
        config_.home_dir = default_home_dir();
    }
    config_.web_dir = resolve_web_dir(config_.web_dir);
    std::error_code ec;
    const fs::path canon = fs::weakly_canonical(config_.web_dir, ec);
    web_root_canonical_ = ec ? config_.web_dir : canon.string();

    jobs_ = std::make_unique<JobManager>(config_.home_dir, config_.max_concurrent_jobs,
                                         config_.job_ttl_seconds, logger_);
    init_httplib_server();
}

HttpServer::~HttpServer() { stop(); }

void HttpServer::init_httplib_server() {
    server_ = std::make_unique<httplib::Server>();
    server_->set_socket_options([](socket_t sock) {
        int opt = 1;
        setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const void*>(&opt),
                   sizeof(opt));
    });
    server_->set_payload_max_length(config_.max_upload_bytes() + 1024ULL * 1024ULL);
    setup_routes();
}

Error HttpServer::bind() {
    const Error cfg_err = config_.validate();
    if (!cfg_err.ok()) {
        return cfg_err;
    }

    jobs_->startup_sweep();

    if (config_.port == 0) {
        for (int attempt = 0; attempt < 10; ++attempt) {
            const int bound = server_->bind_to_any_port(config_.host);
            if (bound > 0 && bound != 5000 && bound != 7000) {
                actual_port_ = bound;
                logger_.info("http", "Bound ephemeral port " + base_url());
                return Error{};
            }
            init_httplib_server();
        }
        return Error{ErrorCode::WriteError, "Failed to bind an ephemeral port", ""};
    }

    int candidate = config_.port;
    for (int tries = 0; tries < 100 && candidate <= 65535; ++tries) {
        if (candidate == 5000 || candidate == 7000) {
            ++candidate;
            continue;
        }
        if (server_->bind_to_port(config_.host, candidate)) {
            actual_port_ = candidate;
            if (candidate != config_.port) {
                logger_.warn("http", "Requested port " + std::to_string(config_.port) +
                                         " was busy; bound " + base_url());
            } else {
                logger_.info("http", "Listening on " + base_url());
            }
            return Error{};
        }
        init_httplib_server();
        ++candidate;
    }

    return Error{ErrorCode::WriteError,
                 "Could not bind any port starting at " + std::to_string(config_.port),
                 "Check running processes or specify --port."};
}

void HttpServer::listen_blocking() {
    running_.store(true);
    server_->listen_after_bind();
    running_.store(false);
}

void HttpServer::start_async() {
    if (running_.load()) {
        return;
    }
    running_.store(true);
    server_thread_ = std::thread([this]() {
        server_->listen_after_bind();
        running_.store(false);
    });
    server_->wait_until_ready();
}

void HttpServer::stop() {
    if (server_) {
        server_->stop();
    }
    if (server_thread_.joinable()) {
        server_thread_.join();
    }
    running_.store(false);
}

std::string HttpServer::base_url() const {
    return "http://" + config_.host + ":" + std::to_string(actual_port_);
}

void HttpServer::apply_security_headers(httplib::Response& res, bool no_store) const {
    res.set_header("Content-Security-Policy",
                   "default-src 'self'; img-src 'self' data:; style-src 'self'; script-src 'self'");
    res.set_header("X-Content-Type-Options", "nosniff");
    res.set_header("X-Frame-Options", "DENY");
    res.set_header("Referrer-Policy", "no-referrer");
    if (no_store) {
        res.set_header("Cache-Control", "no-store");
    }
}

bool HttpServer::check_same_origin(const httplib::Request& req, httplib::Response& res) const {
    if (!req.has_header("Origin")) {
        return true;
    }
    const std::string origin_auth = extract_authority_from_origin(req.get_header_value("Origin"));
    const std::string host_hdr = req.get_header_value("Host");
    if (!host_hdr.empty() && origin_auth == host_hdr) {
        return true;
    }
    const std::string port_str = std::to_string(actual_port_);
    if (origin_auth == "127.0.0.1:" + port_str || origin_auth == "localhost:" + port_str ||
        origin_auth == config_.host + ":" + port_str) {
        return true;
    }
    send_error_json(res, 403, ErrorCode::UnsupportedType, "Cross-origin request rejected",
                    "Use NanoZip from the same origin.");
    return false;
}

bool HttpServer::check_rate_limit(const httplib::Request& req, httplib::Response& res) {
    if (config_.rate_limit_per_min == 0) {
        return true;
    }
    const std::string ip = req.remote_addr.empty() ? "local" : req.remote_addr;
    const auto now = std::chrono::steady_clock::now();
    const auto cutoff = now - std::chrono::minutes(1);

    std::lock_guard<std::mutex> lock(rate_mutex_);
    auto& q = rate_map_[ip];
    while (!q.empty() && q.front() < cutoff) {
        q.pop_front();
    }
    if (q.size() >= config_.rate_limit_per_min) {
        send_error_json(res, 429, ErrorCode::UploadTooLarge, "Rate limit exceeded",
                        "Wait a moment before sending more requests.");
        return false;
    }
    q.push_back(now);
    return true;
}

void HttpServer::serve_static(const std::string& rel_path, httplib::Response& res) const {
    if (rel_path.find("..") != std::string::npos || rel_path.find('\0') != std::string::npos) {
        res.status = 403;
        res.set_content("Forbidden", "text/plain");
        return;
    }

    std::error_code ec;
    const fs::path root(web_root_canonical_);
    const fs::path target = fs::weakly_canonical(root / rel_path, ec);
    if (ec) {
        res.status = 404;
        res.set_content("Not found", "text/plain");
        return;
    }

    // Ensure target stays strictly inside web_root_canonical_.
    const std::string root_str = root.string();
    const std::string target_str = target.string();
    if (target_str.compare(0, root_str.size(), root_str) != 0 ||
        (target_str.size() > root_str.size() && target_str[root_str.size()] != '/' &&
         target_str[root_str.size()] != '\\')) {
        res.status = 403;
        res.set_content("Forbidden", "text/plain");
        return;
    }

    if (!fs::exists(target, ec) || !fs::is_regular_file(target, ec)) {
        res.status = 404;
        res.set_content("Not found", "text/plain");
        return;
    }

    std::ifstream in(target, std::ios::binary | std::ios::ate);
    if (!in.is_open()) {
        res.status = 500;
        res.set_content("Failed reading static asset", "text/plain");
        return;
    }
    const auto sz = in.tellg();
    in.seekg(0, std::ios::beg);
    std::string body(static_cast<std::size_t>(sz), '\0');
    if (sz > 0) {
        in.read(&body[0], sz);
    }
    apply_security_headers(res, false);
    res.status = 200;
    res.set_content(std::move(body), mime_type_for(target));
}

void HttpServer::setup_routes() {
    server_->set_error_handler([this](const httplib::Request& req, httplib::Response& res) {
        apply_security_headers(res, req.path.rfind("/api/", 0) == 0);
        if (res.status == 413 && res.body.empty()) {
            send_error_json(res, 413, ErrorCode::UploadTooLarge,
                            "Upload exceeds maximum limit of " +
                                std::to_string(config_.max_upload_mb) + " MB",
                            "Use a smaller file or raise --max-upload.");
        }
    });

    server_->set_exception_handler(
        [this](const httplib::Request&, httplib::Response& res, std::exception_ptr ep) {
            try {
                if (ep) {
                    std::rethrow_exception(ep);
                }
            } catch (const std::exception& e) {
                logger_.error("http", std::string("Unhandled exception: ") + e.what());
            } catch (...) {
                logger_.error("http", "Unhandled unknown exception");
            }
            apply_security_headers(res, true);
            send_error_json(res, 500, ErrorCode::ReadError, "Internal server error",
                            "Check server logs for details.");
        });

    // Static routes
    server_->Get("/", [this](const httplib::Request&, httplib::Response& res) {
        serve_static("index.html", res);
    });
    server_->Get("/analyze", [this](const httplib::Request&, httplib::Response& res) {
        serve_static("analyze.html", res);
    });
    server_->Get("/history", [this](const httplib::Request&, httplib::Response& res) {
        serve_static("history.html", res);
    });
    server_->Get("/benchmark", [this](const httplib::Request&, httplib::Response& res) {
        serve_static("benchmark.html", res);
    });
    server_->Get("/learn", [this](const httplib::Request&, httplib::Response& res) {
        serve_static("learn.html", res);
    });
    server_->Get(R"(/(css|js|assets)/(.+))",
                 [this](const httplib::Request& req, httplib::Response& res) {
                     const std::string dir = req.matches[1].str();
                     const std::string rest = req.matches[2].str();
                     serve_static(dir + "/" + rest, res);
                 });

    // GET /api/v1/health
    server_->Get("/api/v1/health", [this](const httplib::Request&, httplib::Response& res) {
        apply_security_headers(res, true);
        send_json(res, 200,
                  json{{"status", "ok"},
                       {"app", "NanoZip"},
                       {"version", nanozip::version()},
                       {"port", actual_port_}});
    });

    // GET /api/v1/config
    server_->Get("/api/v1/config", [this](const httplib::Request&, httplib::Response& res) {
        apply_security_headers(res, true);
        send_json(res, 200,
                  json{{"maxUploadMB", config_.max_upload_mb},
                       {"defaultBlockKB", config_.block_kb},
                       {"maxConcurrentJobs", config_.max_concurrent_jobs},
                       {"port", actual_port_},
                       {"host", config_.host}});
    });

    // POST /api/v1/estimate
    server_->Post("/api/v1/estimate", [this](const httplib::Request& req, httplib::Response& res) {
        apply_security_headers(res, true);
        if (!check_same_origin(req, res) || !check_rate_limit(req, res)) {
            return;
        }

        std::string payload;
        if (req.has_file("file")) {
            const auto file = req.get_file_value("file");
            if (file.content.size() > config_.max_upload_bytes()) {
                send_error_json(res, 413, ErrorCode::UploadTooLarge,
                                "Upload exceeds maximum limit of " +
                                    std::to_string(config_.max_upload_mb) + " MB");
                return;
            }
            payload = file.content;
        } else if (req.has_file("text")) {
            payload = req.get_file_value("text").content;
        } else if (req.has_param("text")) {
            payload = req.get_param_value("text");
        } else {
            send_error_json(res, 400, ErrorCode::EmptyInput, "Missing 'file' or 'text' field");
            return;
        }

        const std::string algo =
            req.has_file("algo")
                ? req.get_file_value("algo").content
                : (req.has_param("algo") ? req.get_param_value("algo") : "auto");

        const uint64_t sz = payload.size();
        uint64_t est_size = 36;
        bool will_use_stored = false;

        if (sz > 0) {
            if (algo == "stored") {
                will_use_stored = true;
                est_size = 36 + 9 + sz;
            } else {
                const auto* ptr = reinterpret_cast<const uint8_t*>(payload.data());
                const Frequencies freq = Analyzer::analyze(ptr, sz);
                if (freq.unique_symbols == 1) {
                    if (sz > 1) {
                        est_size = 36 + 9 + 1;
                    } else {
                        will_use_stored = true;
                        est_size = 36 + 9 + 1;
                    }
                } else {
                    const CodeLengths lengths = HuffmanBuilder::build_length_limited(freq, 15);
                    uint64_t bits = 0;
                    for (uint16_t s = 0; s < 256; ++s) {
                        bits += freq.counts[s] * static_cast<uint64_t>(lengths[s]);
                    }
                    const uint64_t packed = (bits + 7ULL) / 8ULL;
                    const uint64_t tbl =
                        (freq.unique_symbols <= 63) ? (1ULL + 2ULL * freq.unique_symbols) : 128ULL;
                    const uint64_t huff_payload = 1ULL + tbl + 4ULL + packed;
                    if (huff_payload >= sz) {
                        will_use_stored = true;
                        est_size = 36 + 9 + sz;
                    } else {
                        est_size = 36 + 9 + huff_payload;
                    }
                }
            }
        }

        const double pct =
            (sz > 0)
                ? ((static_cast<double>(sz) - static_cast<double>(est_size)) /
                   static_cast<double>(sz)) *
                      100.0
                : 0.0;

        send_json(res, 200,
                  json{{"originalSize", sz},
                       {"estimatedSize", est_size},
                       {"estimatedSavedPercent", pct},
                       {"willUseStored", will_use_stored}});
    });

    // POST /api/v1/compress
    server_->Post("/api/v1/compress", [this](const httplib::Request& req, httplib::Response& res) {
        apply_security_headers(res, true);
        if (!check_same_origin(req, res) || !check_rate_limit(req, res)) {
            return;
        }
        jobs_->cleanup_expired();

        if (jobs_->active_job_count() >= config_.max_concurrent_jobs) {
            send_error_json(res, 429, ErrorCode::UploadTooLarge,
                            "Maximum concurrent jobs reached",
                            "Wait for an active job to finish and retry.");
            return;
        }

        std::string content;
        std::string orig_name = "input.bin";
        if (req.has_file("file")) {
            const auto f = req.get_file_value("file");
            content = f.content;
            if (!f.filename.empty()) {
                orig_name = f.filename;
            }
        } else if (req.has_file("text")) {
            content = req.get_file_value("text").content;
            orig_name = req.has_file("filename") ? req.get_file_value("filename").content
                                                 : "pasted.txt";
        } else if (req.has_param("text")) {
            content = req.get_param_value("text");
            orig_name = req.has_param("filename") ? req.get_param_value("filename") : "pasted.txt";
        } else {
            send_error_json(res, 400, ErrorCode::EmptyInput, "Missing 'file' or 'text' upload");
            return;
        }

        if (content.size() > config_.max_upload_bytes()) {
            send_error_json(res, 413, ErrorCode::UploadTooLarge,
                            "Upload exceeds maximum limit of " +
                                std::to_string(config_.max_upload_mb) + " MB");
            return;
        }

        auto get_str = [&](const char* key, const std::string& def) {
            if (req.has_file(key)) {
                return req.get_file_value(key).content;
            }
            if (req.has_param(key)) {
                return req.get_param_value(key);
            }
            return def;
        };

        const std::string algo_str = get_str("algo", "auto");
        CompressOptions copts;
        copts.threads = config_.threads;
        if (algo_str == "auto" || algo_str == "huffman" || algo_str.empty()) {
            copts.algo = Algo::Huffman;
        } else if (algo_str == "stored") {
            copts.algo = Algo::Stored;
        } else if (algo_str == "lz77h") {
            send_error_json(res, 422, ErrorCode::UnsupportedType,
                            "lz77h compression arrives in Phase 7",
                            "Use 'huffman' or 'auto' for now.");
            return;
        } else {
            send_error_json(res, 400, ErrorCode::UnsupportedType,
                            "Unknown algorithm: " + algo_str);
            return;
        }

        if (parse_bool_field(get_str("rle", "false"))) {
            send_error_json(res, 422, ErrorCode::UnsupportedType,
                            "RLE pre-pass arrives in Phase 6");
            return;
        }
        if (!get_str("password", "").empty()) {
            send_error_json(res, 422, ErrorCode::UnsupportedType,
                            "Password encryption arrives in Phase 7");
            return;
        }

        const std::string block_str = get_str("blockKB", std::to_string(config_.block_kb));
        char* end = nullptr;
        const unsigned long block_kb = std::strtoul(block_str.c_str(), &end, 10);
        if (end == block_str.c_str() || *end != '\0' || block_kb < 64 || block_kb > 16384) {
            send_error_json(res, 400, ErrorCode::SizeLimit,
                            "blockKB must be between 64 and 16384");
            return;
        }
        copts.block_size = static_cast<uint32_t>(block_kb) * 1024U;
        copts.include_metadata = true;
        copts.filename = Container::sanitize_filename(orig_name);

        auto dir_res = jobs_->allocate_job_dir();
        if (!dir_res.ok()) {
            send_error_json(res, 500, dir_res.error().code, dir_res.error().message);
            return;
        }
        const std::string job_id = dir_res.value().first;
        const fs::path job_dir = dir_res.value().second;
        const fs::path in_path = job_dir / "input.bin";
        const fs::path out_path = job_dir / "output.nzip";

        {
            std::ofstream out(in_path, std::ios::binary | std::ios::trunc);
            if (!out.is_open()) {
                std::error_code ec;
                fs::remove_all(job_dir, ec);
                send_error_json(res, 500, ErrorCode::WriteError, "Failed staging upload");
                return;
            }
            if (!content.empty()) {
                out.write(content.data(), static_cast<std::streamsize>(content.size()));
            }
            if (!out.good()) {
                std::error_code ec;
                fs::remove_all(job_dir, ec);
                send_error_json(res, 500, ErrorCode::WriteError, "Failed writing staged upload");
                return;
            }
        }

        const std::string dl_name = make_nzip_name(orig_name);
        jobs_->enqueue_compress(job_id, job_dir, in_path.string(), out_path.string(), dl_name,
                                std::move(copts));

        send_json(res, 202,
                  json{{"jobId", job_id},
                       {"state", "queued"},
                       {"events", "/api/v1/jobs/" + job_id + "/events"}});
    });

    // POST /api/v1/decompress
    server_->Post(
        "/api/v1/decompress", [this](const httplib::Request& req, httplib::Response& res) {
            apply_security_headers(res, true);
            if (!check_same_origin(req, res) || !check_rate_limit(req, res)) {
                return;
            }
            jobs_->cleanup_expired();

            if (jobs_->active_job_count() >= config_.max_concurrent_jobs) {
                send_error_json(res, 429, ErrorCode::UploadTooLarge,
                                "Maximum concurrent jobs reached");
                return;
            }

            if (!req.has_file("file")) {
                send_error_json(res, 400, ErrorCode::EmptyInput, "Missing 'file' upload");
                return;
            }
            const auto f = req.get_file_value("file");
            if (f.content.size() > config_.max_upload_bytes()) {
                send_error_json(res, 413, ErrorCode::UploadTooLarge,
                                "Upload exceeds maximum limit of " +
                                    std::to_string(config_.max_upload_mb) + " MB");
                return;
            }
            if ((req.has_file("password") && !req.get_file_value("password").content.empty()) ||
                (req.has_param("password") && !req.get_param_value("password").empty())) {
                send_error_json(res, 422, ErrorCode::UnsupportedType,
                                "Decryption arrives in Phase 7");
                return;
            }

            auto dir_res = jobs_->allocate_job_dir();
            if (!dir_res.ok()) {
                send_error_json(res, 500, dir_res.error().code, dir_res.error().message);
                return;
            }
            const std::string job_id = dir_res.value().first;
            const fs::path job_dir = dir_res.value().second;
            const fs::path in_path = job_dir / "input.nzip";
            const fs::path out_path = job_dir / "restored.bin";

            {
                std::ofstream out(in_path, std::ios::binary | std::ios::trunc);
                if (!out.is_open()) {
                    std::error_code ec;
                    fs::remove_all(job_dir, ec);
                    send_error_json(res, 500, ErrorCode::WriteError, "Failed staging upload");
                    return;
                }
                if (!f.content.empty()) {
                    out.write(f.content.data(), static_cast<std::streamsize>(f.content.size()));
                }
            }

            DecompressOptions dopts;
            dopts.threads = config_.threads;
            dopts.max_output_bytes =
                std::max<uint64_t>(config_.max_upload_bytes() * 4ULL, 512ULL * 1024ULL * 1024ULL);

            const std::string dl_name = strip_nzip_ext(f.filename);
            jobs_->enqueue_decompress(job_id, job_dir, in_path.string(), out_path.string(), dl_name,
                                      std::move(dopts));

            send_json(res, 202,
                      json{{"jobId", job_id},
                           {"state", "queued"},
                           {"events", "/api/v1/jobs/" + job_id + "/events"}});
        });

    // POST /api/v1/verify
    server_->Post("/api/v1/verify", [this](const httplib::Request& req, httplib::Response& res) {
        apply_security_headers(res, true);
        if (!check_same_origin(req, res) || !check_rate_limit(req, res)) {
            return;
        }
        if (!req.has_file("file")) {
            send_error_json(res, 400, ErrorCode::EmptyInput, "Missing 'file' upload");
            return;
        }
        const auto f = req.get_file_value("file");
        if (f.content.size() > config_.max_upload_bytes()) {
            send_error_json(res, 413, ErrorCode::UploadTooLarge, "Upload exceeds maximum limit");
            return;
        }

        auto dir_res = jobs_->allocate_job_dir();
        if (!dir_res.ok()) {
            send_error_json(res, 500, dir_res.error().code, dir_res.error().message);
            return;
        }
        const fs::path job_dir = dir_res.value().second;
        const fs::path tmp_file = job_dir / "verify.nzip";
        {
            std::ofstream out(tmp_file, std::ios::binary | std::ios::trunc);
            if (!f.content.empty()) {
                out.write(f.content.data(), static_cast<std::streamsize>(f.content.size()));
            }
        }

        DecompressOptions dopts;
        dopts.threads = config_.threads;
        const auto v_res = Container::verify_file(tmp_file.string(), dopts);
        std::error_code ec;
        fs::remove_all(job_dir, ec);

        if (!v_res.ok()) {
            send_error_json(res, http_status_for_error(v_res.error().code), v_res.error().code,
                            v_res.error().message, v_res.error().hint);
            return;
        }

        const Stats& s = v_res.value();
        std::ostringstream crc_oss;
        crc_oss << std::hex << std::setw(8) << std::setfill('0') << s.orig_crc32;
        send_json(res, 200,
                  json{{"valid", true},
                       {"originalSize", s.original_size},
                       {"compressedSize", s.compressed_size},
                       {"blocks", s.block_count},
                       {"crc", crc_oss.str()}});
    });

    // GET /api/v1/jobs/{id}
    server_->Get(R"(/api/v1/jobs/([a-fA-F0-9]+))",
                 [this](const httplib::Request& req, httplib::Response& res) {
                     apply_security_headers(res, true);
                     const std::string job_id = req.matches[1].str();
                     JobSnapshot snap;
                     if (!jobs_->get_job(job_id, snap)) {
                         send_error_json(res, 404, ErrorCode::FileNotFound, "Job not found");
                         return;
                     }

                     json j{{"jobId", snap.id},
                            {"type", snap.type},
                            {"state", job_state_name(snap.state)},
                            {"progress", snap.progress},
                            {"stage", snap.stage},
                            {"download", nullptr},
                            {"stats", nullptr},
                            {"error", nullptr}};

                     if (snap.state == JobState::Done) {
                         j["stats"] = stats_to_json(snap.stats);
                         j["download"] = "/api/v1/jobs/" + snap.id + "/download";
                     } else if (snap.state == JobState::Failed ||
                                snap.state == JobState::Cancelled) {
                         j["error"] = {{"code", static_cast<int>(snap.error.code)},
                                       {"name", error_name(snap.error.code)},
                                       {"message", snap.error.message},
                                       {"hint", snap.error.hint}};
                     }
                     send_json(res, 200, j);
                 });

    // GET /api/v1/jobs/{id}/events (SSE)
    server_->Get(
        R"(/api/v1/jobs/([a-fA-F0-9]+)/events)",
        [this](const httplib::Request& req, httplib::Response& res) {
            apply_security_headers(res, true);
            const std::string job_id = req.matches[1].str();
            JobSnapshot initial;
            if (!jobs_->get_job(job_id, initial)) {
                send_error_json(res, 404, ErrorCode::FileNotFound, "Job not found");
                return;
            }

            struct SseState {
                uint64_t last_ver = 0;
                bool sent_initial = false;
                bool finished = false;
            };
            auto sse = std::make_shared<SseState>();

            res.set_chunked_content_provider(
                "text/event-stream",
                [this, job_id, sse](std::size_t, httplib::DataSink& sink) -> bool {
                    if (sse->finished) {
                        sink.done();
                        return false;
                    }

                    JobSnapshot snap;
                    if (!sse->sent_initial) {
                        if (!jobs_->get_job(job_id, snap)) {
                            sink.done();
                            return false;
                        }
                        sse->sent_initial = true;
                        sse->last_ver = snap.version;
                    } else {
                        if (!jobs_->wait_for_update(job_id, sse->last_ver,
                                                    std::chrono::milliseconds(400), snap)) {
                            sink.done();
                            return false;
                        }
                        if (snap.version == sse->last_ver && !is_terminal_state(snap.state)) {
                            const char* ping = ": keepalive\n\n";
                            return sink.write(ping, std::strlen(ping));
                        }
                        sse->last_ver = snap.version;
                    }

                    std::string chunk;
                    if (!is_terminal_state(snap.state)) {
                        json ev = {{"progress", snap.progress}, {"stage", snap.stage}};
                        chunk = "event: progress\ndata: " + ev.dump() + "\n\n";
                    } else {
                        json ev = {{"state", job_state_name(snap.state)}};
                        if (snap.state != JobState::Done) {
                            ev["error"] = {{"code", static_cast<int>(snap.error.code)},
                                           {"name", error_name(snap.error.code)},
                                           {"message", snap.error.message},
                                           {"hint", snap.error.hint}};
                        }
                        chunk = "event: done\ndata: " + ev.dump() + "\n\n";
                        sse->finished = true;
                    }
                    if (!sink.write(chunk.data(), chunk.size())) {
                        return false;
                    }
                    if (sse->finished) {
                        sink.done();
                    }
                    return true;
                });
        });

    // GET /api/v1/jobs/{id}/download
    server_->Get(
        R"(/api/v1/jobs/([a-fA-F0-9]+)/download)",
        [this](const httplib::Request& req, httplib::Response& res) {
            apply_security_headers(res, true);
            const std::string job_id = req.matches[1].str();
            JobSnapshot snap;
            if (!jobs_->get_job(job_id, snap)) {
                send_error_json(res, 404, ErrorCode::FileNotFound, "Job not found");
                return;
            }
            if (snap.state != JobState::Done || snap.result_path.empty()) {
                send_error_json(res, 409, ErrorCode::Cancelled, "Job result is not ready");
                return;
            }

            std::ifstream in(snap.result_path, std::ios::binary | std::ios::ate);
            if (!in.is_open()) {
                send_error_json(res, 404, ErrorCode::FileNotFound, "Result file no longer exists");
                return;
            }
            const auto sz = in.tellg();
            in.seekg(0, std::ios::beg);
            std::string body(static_cast<std::size_t>(sz), '\0');
            if (sz > 0) {
                in.read(&body[0], sz);
            }

            const std::string clean_dl = Container::sanitize_filename(snap.download_name);
            const std::string disp = "attachment; filename=\"" + ascii_fallback_name(clean_dl) +
                                     "\"; filename*=UTF-8''" + percent_encode_rfc5987(clean_dl);
            res.set_header("Content-Disposition", disp);
            res.status = 200;
            res.set_content(std::move(body), "application/octet-stream");
        });

    // DELETE /api/v1/jobs/{id}
    server_->Delete(
        R"(/api/v1/jobs/([a-fA-F0-9]+))",
        [this](const httplib::Request& req, httplib::Response& res) {
            apply_security_headers(res, true);
            if (!check_same_origin(req, res)) {
                return;
            }
            const std::string job_id = req.matches[1].str();
            const auto c_res = jobs_->cancel_job(job_id);
            if (!c_res.ok()) {
                send_error_json(res, 404, ErrorCode::FileNotFound, "Job not found");
                return;
            }
            send_json(res, 200, json{{"jobId", job_id}, {"state", "cancelled"}});
        });
}

}  // namespace nanozip::server
