#pragma once

#include "httplib.h"
#include "server/config.hpp"
#include "server/history.hpp"
#include "server/job_manager.hpp"
#include "server/logger.hpp"

#include <atomic>
#include <chrono>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

namespace nanozip::server {

class HttpServer {
public:
    explicit HttpServer(ServerConfig config);
    ~HttpServer();

    HttpServer(const HttpServer&) = delete;
    HttpServer& operator=(const HttpServer&) = delete;

    [[nodiscard]] Error bind();
    void listen_blocking();
    void start_async();
    void stop();

    [[nodiscard]] int actual_port() const noexcept { return actual_port_; }
    [[nodiscard]] const ServerConfig& config() const noexcept { return config_; }
    [[nodiscard]] std::string base_url() const;

private:
    void init_httplib_server();
    void setup_routes();
    bool check_rate_limit(const httplib::Request& req, httplib::Response& res);
    bool check_same_origin(const httplib::Request& req, httplib::Response& res) const;
    void apply_security_headers(httplib::Response& res, bool no_store) const;
    void serve_static(const std::string& rel_path, httplib::Response& res) const;

    ServerConfig config_;
    Logger logger_;
    std::unique_ptr<HistoryStore> history_;
    std::unique_ptr<JobManager> jobs_;
    std::unique_ptr<httplib::Server> server_;
    std::string web_root_canonical_;
    int actual_port_ = 0;
    std::atomic<bool> running_{false};
    std::thread server_thread_;

    std::mutex rate_mutex_;
    std::unordered_map<std::string, std::deque<std::chrono::steady_clock::time_point>> rate_map_;
};

}  // namespace nanozip::server
