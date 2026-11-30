#include "server/http_server.hpp"

#include "json.hpp"
#include "nanozip/analyzer.hpp"
#include "nanozip/archive.hpp"
#include "nanozip/canonical.hpp"
#include "nanozip/container.hpp"
#include "nanozip/crypto.hpp"
#include "nanozip/huffman.hpp"
#include "nanozip/lz77h.hpp"
#include "nanozip/nanozip.hpp"
#include "nanozip/sha256.hpp"
#include "server/benchmark.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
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
                {"encrypted", s.encrypted},
                {"blocks", s.block_count},
                {"entropy", s.entropy},
                {"avgCodeLength", s.avg_code_length},
                {"efficiency", s.efficiency},
                {"crc", crc_oss.str()},
                {"durationMs", s.duration_ms},
                {"throughputMBps", s.throughput_mbps}};
}

std::string trim_ascii(std::string s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) {
        s.erase(s.begin());
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) {
        s.pop_back();
    }
    return s;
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

std::string format_byte_label_api(uint8_t byte) {
    if (byte == '\n') {
        return "0x0A (LF)";
    }
    if (byte == '\r') {
        return "0x0D (CR)";
    }
    if (byte == '\t') {
        return "0x09 (TAB)";
    }
    if (byte == ' ') {
        return "0x20 (SPACE)";
    }
    if (byte >= 0x21 && byte <= 0x7E) {
        return std::string(1, static_cast<char>(byte));
    }
    std::ostringstream oss;
    oss << "0x" << std::uppercase << std::hex << std::setw(2) << std::setfill('0')
        << static_cast<int>(byte);
    return oss.str();
}

std::string format_code_bits_api(uint64_t code, uint8_t length) {
    if (length == 0) {
        return "";
    }
    std::string out;
    out.reserve(length);
    for (int i = static_cast<int>(length) - 1; i >= 0; --i) {
        out.push_back(((code >> i) & 1ULL) != 0ULL ? '1' : '0');
    }
    return out;
}

json tree_node_to_json(const HuffmanNode* node) {
    if (node == nullptr) {
        return nullptr;
    }
    json j{{"id", node->order},
           {"weight", node->weight},
           {"symbol", node->is_leaf() ? json(node->symbol) : json(nullptr)},
           {"char", node->is_leaf() ? json(format_byte_label_api(static_cast<uint8_t>(node->symbol)))
                                    : json("*")},
           {"left", tree_node_to_json(node->left.get())},
           {"right", tree_node_to_json(node->right.get())}};
    return j;
}

std::string hex_slice(const uint8_t* data, std::size_t len) {
    std::ostringstream oss;
    oss << std::hex << std::setfill('0');
    for (std::size_t i = 0; i < len; ++i) {
        if (i > 0) {
            oss << ' ';
        }
        oss << std::setw(2) << static_cast<int>(data[i]);
    }
    return oss.str();
}

json annotate_nzip_fields(const uint8_t* data, std::size_t size) {
    json fields = json::array();
    auto read_u16 = [](const uint8_t* p) {
        return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8U);
    };
    auto read_u32 = [](const uint8_t* p) {
        return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8U) |
               (static_cast<uint32_t>(p[2]) << 16U) | (static_cast<uint32_t>(p[3]) << 24U);
    };
    auto read_u64 = [](const uint8_t* p) {
        uint64_t v = 0;
        for (int i = 0; i < 8; ++i) {
            v |= static_cast<uint64_t>(p[i]) << (8 * i);
        }
        return v;
    };

    if (size < 4) {
        return fields;
    }
    std::string magic_str(reinterpret_cast<const char*>(data), 4);
    fields.push_back({{"offset", 0},
                      {"length", 4},
                      {"name", "magic"},
                      {"hex", hex_slice(data, 4)},
                      {"value", magic_str},
                      {"description", "Container magic signature (expected NZIP)"}});
    if (magic_str != "NZIP" || size < 28) {
        return fields;
    }

    const uint8_t version = data[4];
    const uint8_t flags = data[5];
    const uint8_t algo = data[6];
    const uint8_t reserved = data[7];
    const uint64_t orig_size = read_u64(data + 8);
    const uint32_t block_size = read_u32(data + 16);
    const uint32_t block_count = read_u32(data + 20);
    const uint32_t orig_crc = read_u32(data + 24);

    fields.push_back({{"offset", 4},
                      {"length", 1},
                      {"name", "version"},
                      {"hex", hex_slice(data + 4, 1)},
                      {"value", std::to_string(version)},
                      {"description", "Format version"}});
    fields.push_back({{"offset", 5},
                      {"length", 1},
                      {"name", "flags"},
                      {"hex", hex_slice(data + 5, 1)},
                      {"value", std::to_string(flags)},
                      {"description", "Bit0=all_stored, Bit1=encrypted, Bit2=rle, Bit3=metadata"}});
    fields.push_back({{"offset", 6},
                      {"length", 1},
                      {"name", "algo"},
                      {"hex", hex_slice(data + 6, 1)},
                      {"value", Stats::algo_name(algo, (flags & kFlagAllStored) != 0)},
                      {"description", "0=stored, 1=huffman, 2=lz77h, 3=adaptive"}});
    fields.push_back({{"offset", 7},
                      {"length", 1},
                      {"name", "reserved"},
                      {"hex", hex_slice(data + 7, 1)},
                      {"value", std::to_string(reserved)},
                      {"description", "Reserved byte (must be 0)"}});
    fields.push_back({{"offset", 8},
                      {"length", 8},
                      {"name", "orig_size"},
                      {"hex", hex_slice(data + 8, 8)},
                      {"value", std::to_string(orig_size) + " B"},
                      {"description", "Original uncompressed size (little-endian u64)"}});
    fields.push_back({{"offset", 16},
                      {"length", 4},
                      {"name", "block_size"},
                      {"hex", hex_slice(data + 16, 4)},
                      {"value", std::to_string(block_size) + " B"},
                      {"description", "Nominal block size (little-endian u32)"}});
    fields.push_back({{"offset", 20},
                      {"length", 4},
                      {"name", "block_count"},
                      {"hex", hex_slice(data + 20, 4)},
                      {"value", std::to_string(block_count)},
                      {"description", "Number of blocks"}});
    std::ostringstream crc_ss;
    crc_ss << "0x" << std::hex << std::setw(8) << std::setfill('0') << orig_crc;
    fields.push_back({{"offset", 24},
                      {"length", 4},
                      {"name", "orig_crc32"},
                      {"hex", hex_slice(data + 24, 4)},
                      {"value", crc_ss.str()},
                      {"description", "IEEE 802.3 CRC-32 of original data"}});

    std::size_t pos = 28;
    if ((flags & kFlagMetadata) != 0 && pos + 2 <= size) {
        const uint16_t name_len = read_u16(data + pos);
        fields.push_back({{"offset", pos},
                          {"length", 2},
                          {"name", "name_len"},
                          {"hex", hex_slice(data + pos, 2)},
                          {"value", std::to_string(name_len)},
                          {"description", "Metadata filename length"}});
        pos += 2;
        if (pos + name_len <= size) {
            std::string fname(reinterpret_cast<const char*>(data + pos), name_len);
            fields.push_back({{"offset", pos},
                              {"length", name_len},
                              {"name", "filename"},
                              {"hex", hex_slice(data + pos, std::min<std::size_t>(name_len, 24))},
                              {"value", Container::sanitize_filename(fname)},
                              {"description", "Stored UTF-8 filename"}});
            pos += name_len;
        }
        if (pos + 8 <= size) {
            const uint64_t mtime = read_u64(data + pos);
            fields.push_back({{"offset", pos},
                              {"length", 8},
                              {"name", "mtime"},
                              {"hex", hex_slice(data + pos, 8)},
                              {"value", std::to_string(mtime)},
                              {"description", "Modified Unix timestamp"}});
            pos += 8;
        }
    }

    if (pos + 4 <= size) {
        std::ostringstream hss;
        hss << "0x" << std::hex << std::setw(8) << std::setfill('0') << read_u32(data + pos);
        fields.push_back({{"offset", pos},
                          {"length", 4},
                          {"name", "header_crc32"},
                          {"hex", hex_slice(data + pos, 4)},
                          {"value", hss.str()},
                          {"description", "CRC-32 over header + metadata"}});
        pos += 4;
    }

    if (block_count > 0 && pos + 9 <= size) {
        const uint8_t btype = data[pos];
        const uint32_t raw_len = read_u32(data + pos + 1);
        const uint32_t pay_len = read_u32(data + pos + 5);
        fields.push_back({{"offset", pos},
                          {"length", 9},
                          {"name", "block[0].header"},
                          {"hex", hex_slice(data + pos, 9)},
                          {"value", "type=" + std::to_string(btype) + " raw=" +
                                        std::to_string(raw_len) + " payload=" +
                                        std::to_string(pay_len)},
                          {"description", "First block header (0=stored, 1=huffman, 2=single)"}});
        pos += 9;
        if (btype == 1 && pos < size) {
            const uint8_t tmode = data[pos];
            fields.push_back({{"offset", pos},
                              {"length", 1},
                              {"name", "block[0].table_mode"},
                              {"hex", hex_slice(data + pos, 1)},
                              {"value", tmode == 0 ? "dense (128B)" : "sparse"},
                              {"description", "Canonical length table encoding"}});
        }
    }

    if (size >= 4 && std::memcmp(data + size - 4, "NZED", 4) == 0) {
        fields.push_back({{"offset", size - 4},
                          {"length", 4},
                          {"name", "footer"},
                          {"hex", hex_slice(data + size - 4, 4)},
                          {"value", "NZED"},
                          {"description", "End-of-container marker"}});
    }

    return fields;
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

    history_ = std::make_unique<HistoryStore>(config_.home_dir);
    jobs_ = std::make_unique<JobManager>(config_.home_dir, config_.max_concurrent_jobs,
                                         config_.job_ttl_seconds, logger_, history_.get());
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
    if (!res.has_header("Content-Security-Policy")) {
        res.set_header(
            "Content-Security-Policy",
            "default-src 'self'; img-src 'self' data:; style-src 'self'; script-src 'self'");
        res.set_header("X-Content-Type-Options", "nosniff");
        res.set_header("X-Frame-Options", "DENY");
        res.set_header("Referrer-Policy", "no-referrer");
    }
    if (no_store && !res.has_header("Cache-Control")) {
        res.set_header("Cache-Control", "no-store");
    }
}

bool HttpServer::check_same_origin(const httplib::Request& req, httplib::Response& res) const {
    if (!req.has_header("Origin")) {
        return true;
    }
    const std::string origin_auth = extract_authority_from_origin(req.get_header_value("Origin"));
    const std::string host_hdr = req.get_header_value("Host");
    const std::string xfh_raw = config_.trust_proxy ? req.get_header_value("X-Forwarded-Host") : "";
    std::string xfh_hdr;
    if (!xfh_raw.empty()) {
        const std::size_t comma = xfh_raw.find(',');
        xfh_hdr = trim_ascii(comma == std::string::npos ? xfh_raw : xfh_raw.substr(0, comma));
    }
    const std::string port_str = std::to_string(actual_port_);
    const bool loopback_only =
        (config_.host == "127.0.0.1" || config_.host == "::1" || config_.host == "localhost");
    const bool is_loopback_origin =
        (origin_auth == "127.0.0.1:" + port_str || origin_auth == "localhost:" + port_str ||
         origin_auth == "[::1]:" + port_str);

    if (loopback_only) {
        if (is_loopback_origin) {
            return true;
        }
    } else if (is_loopback_origin || origin_auth == config_.host + ":" + port_str ||
               (!host_hdr.empty() && origin_auth == host_hdr) ||
               (!xfh_hdr.empty() && origin_auth == xfh_hdr)) {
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
    std::string ip = req.remote_addr.empty() ? "local" : req.remote_addr;
    if (config_.trust_proxy) {
        if (req.has_header("X-Forwarded-For")) {
            const std::string xff = req.get_header_value("X-Forwarded-For");
            // Take the rightmost entry added by the trusted local proxy/ALB to resist header spoofing.
            const std::size_t comma = xff.rfind(',');
            std::string candidate = trim_ascii((comma == std::string::npos) ? xff : xff.substr(comma + 1));
            if (!candidate.empty()) {
                ip = std::move(candidate);
            }
        } else if (req.has_header("X-Real-IP")) {
            std::string real_ip = trim_ascii(req.get_header_value("X-Real-IP"));
            if (!real_ip.empty()) {
                ip = std::move(real_ip);
            }
        }
    }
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
                    uint64_t best_payload = huff_payload;
                    if (algo == "lz77h" || algo == "auto") {
                        const std::size_t sample_sz = std::min<std::size_t>(sz, 64U * 1024U);
                        const auto lz_sample = Lz77hCodec::encode_block(ptr, sample_sz);
                        if (!lz_sample.empty() && lz_sample.size() < sample_sz) {
                            const uint64_t est_lz =
                                (sample_sz == sz)
                                    ? static_cast<uint64_t>(lz_sample.size())
                                    : static_cast<uint64_t>(
                                          (static_cast<double>(lz_sample.size()) /
                                           static_cast<double>(sample_sz)) *
                                          static_cast<double>(sz));
                            if (algo == "lz77h" || est_lz < best_payload) {
                                best_payload = est_lz;
                            }
                        } else if (algo == "lz77h") {
                            best_payload = sz;
                        }
                    }
                    if (best_payload >= sz) {
                        will_use_stored = true;
                        est_size = 36 + 9 + sz;
                    } else {
                        est_size = 36 + 9 + best_payload;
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
        if (algo_str == "auto" || algo_str.empty()) {
            copts.algo = Algo::Adaptive;
        } else if (algo_str == "huffman") {
            copts.algo = Algo::Huffman;
        } else if (algo_str == "stored") {
            copts.algo = Algo::Stored;
        } else if (algo_str == "lz77h") {
            copts.algo = Algo::Lz77h;
        } else {
            send_error_json(res, 400, ErrorCode::UnsupportedType,
                            "Unknown algorithm: " + algo_str);
            return;
        }

        copts.rle = parse_bool_field(get_str("rle", "false"));
        copts.password = get_str("password", "");
        const std::string kdf_str = get_str("kdf", "interactive");
        if (kdf_str == "moderate") {
            copts.kdf_preset = KdfPreset::Moderate;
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
            DecompressOptions dopts;
            dopts.threads = config_.threads;
            dopts.max_output_bytes =
                std::max<uint64_t>(config_.max_upload_bytes() * 4ULL, 512ULL * 1024ULL * 1024ULL);
            if (req.has_file("password")) {
                dopts.password = req.get_file_value("password").content;
            } else if (req.has_param("password")) {
                dopts.password = req.get_param_value("password");
            }

            auto dir_res = jobs_->allocate_job_dir();
            if (!dir_res.ok()) {
                secure_zero(dopts.password);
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
                    secure_zero(dopts.password);
                    std::error_code ec;
                    fs::remove_all(job_dir, ec);
                    send_error_json(res, 500, ErrorCode::WriteError, "Failed staging upload");
                    return;
                }
                if (!f.content.empty()) {
                    out.write(f.content.data(), static_cast<std::streamsize>(f.content.size()));
                }
            }

            const std::string dl_name = strip_nzip_ext(f.filename);
            jobs_->enqueue_decompress(job_id, job_dir, in_path.string(), out_path.string(), dl_name,
                                      std::move(dopts));

            send_json(res, 202,
                      json{{"jobId", job_id},
                           {"state", "queued"},
                           {"events", "/api/v1/jobs/" + job_id + "/events"}});
        });

    // POST /api/v1/archive
    server_->Post("/api/v1/archive", [this](const httplib::Request& req, httplib::Response& res) {
        apply_security_headers(res, true);
        if (!check_same_origin(req, res) || !check_rate_limit(req, res)) {
            return;
        }
        jobs_->cleanup_expired();
        if (jobs_->active_job_count() >= config_.max_concurrent_jobs) {
            send_error_json(res, 429, ErrorCode::UploadTooLarge, "Maximum concurrent jobs reached");
            return;
        }

        const auto files = req.get_file_values("file");
        if (files.empty()) {
            send_error_json(res, 400, ErrorCode::EmptyInput, "Missing 'file' uploads");
            return;
        }

        uint64_t total_bytes = 0;
        for (const auto& f : files) {
            total_bytes += f.content.size();
        }
        if (total_bytes > config_.max_upload_bytes()) {
            send_error_json(res, 413, ErrorCode::UploadTooLarge,
                            "Combined upload exceeds maximum limit");
            return;
        }

        auto dir_res = jobs_->allocate_job_dir();
        if (!dir_res.ok()) {
            send_error_json(res, 500, dir_res.error().code, dir_res.error().message);
            return;
        }
        const std::string job_id = dir_res.value().first;
        const fs::path job_dir = dir_res.value().second;

        std::vector<ArchiveInput> inputs;
        inputs.reserve(files.size());
        for (std::size_t i = 0; i < files.size(); ++i) {
            const fs::path staged = job_dir / ("upload_" + std::to_string(i) + ".bin");
            std::ofstream out(staged, std::ios::binary | std::ios::trunc);
            if (!out.is_open()) {
                std::error_code ec;
                fs::remove_all(job_dir, ec);
                send_error_json(res, 500, ErrorCode::WriteError, "Failed staging upload");
                return;
            }
            if (!files[i].content.empty()) {
                out.write(files[i].content.data(),
                          static_cast<std::streamsize>(files[i].content.size()));
            }
            std::string rel = Archive::normalize_relative_path(files[i].filename);
            if (!Archive::is_safe_relative_path(rel)) {
                rel = Container::sanitize_filename(files[i].filename);
            }
            if (rel.empty()) {
                rel = "file_" + std::to_string(i);
            }
            inputs.push_back(ArchiveInput{staged.string(), rel});
        }

        CompressOptions copts;
        copts.threads = config_.threads;
        copts.rle = req.has_file("rle")
                        ? parse_bool_field(req.get_file_value("rle").content)
                        : (req.has_param("rle") && parse_bool_field(req.get_param_value("rle")));

        const fs::path out_nzar = job_dir / "archive.nzar";
        jobs_->enqueue_archive(job_id, job_dir, std::move(inputs), out_nzar.string(),
                               "nanozip-archive.nzar", std::move(copts));

        send_json(res, 202,
                  json{{"jobId", job_id},
                       {"state", "queued"},
                       {"events", "/api/v1/jobs/" + job_id + "/events"}});
    });

    // POST /api/v1/archive/list
    server_->Post(
        "/api/v1/archive/list", [this](const httplib::Request& req, httplib::Response& res) {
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
                send_error_json(res, 413, ErrorCode::UploadTooLarge, "Upload exceeds limit");
                return;
            }

            auto dir_res = jobs_->allocate_job_dir();
            if (!dir_res.ok()) {
                send_error_json(res, 500, dir_res.error().code, dir_res.error().message);
                return;
            }
            const fs::path job_dir = dir_res.value().second;
            const fs::path tmp_nzar = job_dir / "inspect.nzar";
            {
                std::ofstream out(tmp_nzar, std::ios::binary | std::ios::trunc);
                if (!f.content.empty()) {
                    out.write(f.content.data(), static_cast<std::streamsize>(f.content.size()));
                }
            }

            const auto list_res = Archive::list(tmp_nzar.string());
            std::error_code ec;
            fs::remove_all(job_dir, ec);
            if (!list_res.ok()) {
                send_error_json(res, http_status_for_error(list_res.error().code),
                                list_res.error().code, list_res.error().message,
                                list_res.error().hint);
                return;
            }

            json entries_json = json::array();
            uint64_t total_orig = 0;
            for (const auto& e : list_res.value()) {
                total_orig += e.size;
                entries_json.push_back({{"path", e.path},
                                        {"kind", e.kind == EntryKind::Directory ? "dir" : "file"},
                                        {"size", e.size},
                                        {"compSize", e.comp_size},
                                        {"mtime", e.mtime}});
            }
            send_json(res, 200,
                      json{{"entryCount", list_res.value().size()},
                           {"totalOriginalSize", total_orig},
                           {"archiveSize", f.content.size()},
                           {"entries", entries_json}});
        });

    // POST /api/v1/archive/extract
    server_->Post(
        "/api/v1/archive/extract", [this](const httplib::Request& req, httplib::Response& res) {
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
                send_error_json(res, 413, ErrorCode::UploadTooLarge, "Upload exceeds limit");
                return;
            }
            const std::string entry_path =
                req.has_file("entry")
                    ? req.get_file_value("entry").content
                    : (req.has_param("entry") ? req.get_param_value("entry") : "");
            if (entry_path.empty()) {
                send_error_json(res, 400, ErrorCode::EmptyInput,
                                "Missing 'entry' path to extract");
                return;
            }

            auto dir_res = jobs_->allocate_job_dir();
            if (!dir_res.ok()) {
                send_error_json(res, 500, dir_res.error().code, dir_res.error().message);
                return;
            }
            const fs::path job_dir = dir_res.value().second;
            const fs::path tmp_nzar = job_dir / "extract.nzar";
            {
                std::ofstream out(tmp_nzar, std::ios::binary | std::ios::trunc);
                if (!f.content.empty()) {
                    out.write(f.content.data(), static_cast<std::streamsize>(f.content.size()));
                }
            }

            DecompressOptions dopts;
            dopts.threads = config_.threads;
            dopts.max_output_bytes =
                std::max<uint64_t>(config_.max_upload_bytes() * 4ULL, 512ULL * 1024ULL * 1024ULL);

            const auto ex_res = Archive::extract_entry_bytes(tmp_nzar.string(), entry_path, dopts);
            std::error_code ec;
            fs::remove_all(job_dir, ec);
            if (!ex_res.ok()) {
                send_error_json(res, http_status_for_error(ex_res.error().code),
                                ex_res.error().code, ex_res.error().message, ex_res.error().hint);
                return;
            }

            const std::string dl_name = Container::sanitize_filename(entry_path);
            const std::string disp = "attachment; filename=\"" + ascii_fallback_name(dl_name) +
                                     "\"; filename*=UTF-8''" + percent_encode_rfc5987(dl_name);
            res.set_header("Content-Disposition", disp);
            res.status = 200;
            std::string body(reinterpret_cast<const char*>(ex_res.value().data()),
                             ex_res.value().size());
            res.set_content(std::move(body), "application/octet-stream");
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
        if (req.has_file("password")) {
            dopts.password = req.get_file_value("password").content;
        } else if (req.has_param("password")) {
            dopts.password = req.get_param_value("password");
        }
        const auto v_res = Container::verify_file(tmp_file.string(), dopts);
        secure_zero(dopts.password);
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
        const std::string file_sha256 = Sha256::hex(
            reinterpret_cast<const uint8_t*>(f.content.data()), f.content.size());
        send_json(res, 200,
                  json{{"valid", true},
                       {"originalSize", s.original_size},
                       {"compressedSize", s.compressed_size},
                       {"blocks", s.block_count},
                       {"crc", crc_oss.str()},
                       {"sha256", file_sha256}});
    });

    // POST /api/v1/analyze
    server_->Post("/api/v1/analyze", [this](const httplib::Request& req, httplib::Response& res) {
        apply_security_headers(res, true);
        if (!check_same_origin(req, res) || !check_rate_limit(req, res)) {
            return;
        }

        std::string payload;
        if (req.has_file("file")) {
            const auto f = req.get_file_value("file");
            if (f.content.size() > config_.max_upload_bytes()) {
                send_error_json(res, 413, ErrorCode::UploadTooLarge, "Upload exceeds limit");
                return;
            }
            payload = f.content;
        } else if (req.has_file("text")) {
            payload = req.get_file_value("text").content;
        } else if (req.has_param("text")) {
            payload = req.get_param_value("text");
        } else {
            send_error_json(res, 400, ErrorCode::EmptyInput, "Missing 'file' or 'text' field");
            return;
        }

        std::size_t limit = 256;
        const std::string limit_str = req.has_file("limit")
                                          ? req.get_file_value("limit").content
                                          : (req.has_param("limit") ? req.get_param_value("limit")
                                                                    : "256");
        if (!limit_str.empty()) {
            const long v = std::strtol(limit_str.c_str(), nullptr, 10);
            if (v >= 1 && v <= 256) {
                limit = static_cast<std::size_t>(v);
            }
        }

        constexpr std::size_t kMaxAnalyzeBytes = 1024ULL * 1024ULL;
        const bool sampled = payload.size() > kMaxAnalyzeBytes;
        const std::size_t sample_len = std::min(payload.size(), kMaxAnalyzeBytes);
        const auto* ptr = reinterpret_cast<const uint8_t*>(payload.data());

        const Frequencies freq = Analyzer::analyze(ptr, sample_len);
        const HuffmanTreeResult tree = HuffmanBuilder::build(freq);
        const CodeLengths lengths = HuffmanBuilder::build_length_limited(freq, 15);
        const auto codes_res = CanonicalCoder::build_codes(lengths);
        if (!codes_res.ok()) {
            send_error_json(res, 500, codes_res.error().code, codes_res.error().message);
            return;
        }
        const CodeTable& codes = codes_res.value();

        struct FreqItem {
            uint8_t byte;
            uint64_t count;
        };
        std::vector<FreqItem> freq_items;
        freq_items.reserve(freq.unique_symbols);
        uint64_t total_bits = 0;
        for (uint16_t s = 0; s < 256; ++s) {
            if (freq.counts[s] > 0) {
                freq_items.push_back(FreqItem{static_cast<uint8_t>(s), freq.counts[s]});
                total_bits += freq.counts[s] * static_cast<uint64_t>(lengths[s]);
            }
        }

        std::sort(freq_items.begin(), freq_items.end(), [](const FreqItem& a, const FreqItem& b) {
            if (a.count != b.count) {
                return a.count > b.count;
            }
            return a.byte < b.byte;
        });

        json freq_json = json::array();
        for (std::size_t i = 0; i < freq_items.size() && i < limit; ++i) {
            const auto& fi = freq_items[i];
            freq_json.push_back({{"byte", fi.byte},
                                 {"char", format_byte_label_api(fi.byte)},
                                 {"count", fi.count}});
        }

        std::vector<FreqItem> code_order = freq_items;
        std::sort(code_order.begin(), code_order.end(),
                  [&lengths](const FreqItem& a, const FreqItem& b) {
                      if (lengths[a.byte] != lengths[b.byte]) {
                          return lengths[a.byte] < lengths[b.byte];
                      }
                      return a.byte < b.byte;
                  });

        json codes_json = json::array();
        for (std::size_t i = 0; i < code_order.size() && i < limit; ++i) {
            const uint8_t b = code_order[i].byte;
            const uint8_t len = lengths[b];
            codes_json.push_back({{"byte", b},
                                  {"char", format_byte_label_api(b)},
                                  {"length", len},
                                  {"code", format_code_bits_api(codes[b].code, len)},
                                  {"bits", code_order[i].count * static_cast<uint64_t>(len)}});
        }

        json steps_json = json::array();
        for (const auto& st : tree.steps) {
            json left_obj = {
                {"id", st.left_id},
                {"sym", st.left_symbol >= 0 ? json(st.left_symbol) : json(nullptr)},
                {"char",
                 st.left_symbol >= 0
                     ? json(format_byte_label_api(static_cast<uint8_t>(st.left_symbol)))
                     : json("*")},
                {"w", st.left_weight},
            };
            json right_obj = {
                {"id", st.right_id},
                {"sym", st.right_symbol >= 0 ? json(st.right_symbol) : json(nullptr)},
                {"char",
                 st.right_symbol >= 0
                     ? json(format_byte_label_api(static_cast<uint8_t>(st.right_symbol)))
                     : json("*")},
                {"w", st.right_weight},
            };
            steps_json.push_back({{"merge", json::array({left_obj, right_obj})},
                                  {"result", st.merged_weight},
                                  {"resultId", st.merged_id}});
        }

        const double avg_len =
            (sample_len > 0)
                ? (static_cast<double>(total_bits) / static_cast<double>(sample_len))
                : 0.0;
        const double efficiency =
            (freq.unique_symbols <= 1 && sample_len > 0)
                ? 1.0
                : ((avg_len > 0.0 && freq.entropy > 0.0) ? (freq.entropy / avg_len) : 0.0);

        json why_notes = json::array();
        if (sample_len > 0 && sample_len < 128) {
            why_notes.push_back(
                "Input is tiny (< 128 B): the 36-byte .nzip container and code table overhead "
                "typically exceed raw savings, triggering stored fallback.");
        }
        if (freq.entropy > 7.5) {
            why_notes.push_back(
                "High Shannon entropy (> 7.5 bits/byte): byte frequencies are nearly uniform, "
                "leaving almost no redundancy for order-0 Huffman coding.");
        }
        if (sample_len >= 4) {
            if (ptr[0] == 0xFF && ptr[1] == 0xD8 && ptr[2] == 0xFF) {
                why_notes.push_back("Detected JPEG signature: image data is already compressed.");
            } else if (ptr[0] == 0x89 && ptr[1] == 'P' && ptr[2] == 'N' && ptr[3] == 'G') {
                why_notes.push_back("Detected PNG signature: DEFLATE-compressed image.");
            } else if (ptr[0] == 'P' && ptr[1] == 'K') {
                why_notes.push_back("Detected ZIP signature: archive is already compressed.");
            } else if (ptr[0] == 0x1F && ptr[1] == 0x8B) {
                why_notes.push_back("Detected gzip signature: stream is already compressed.");
            } else if (ptr[0] == 'N' && ptr[1] == 'Z' && ptr[2] == 'I' && ptr[3] == 'P') {
                why_notes.push_back("Detected NanoZip (.nzip) container: already compressed.");
            }
        }

        send_json(res, 200,
                  json{{"size", payload.size()},
                       {"analyzedSize", sample_len},
                       {"sampled", sampled},
                       {"unique", freq.unique_symbols},
                       {"entropy", freq.entropy},
                       {"avgCodeLength", avg_len},
                       {"efficiency", efficiency},
                       {"totalBits", total_bits},
                       {"sha256", Sha256::hex(ptr, sample_len)},
                       {"whyNotes", why_notes},
                       {"frequencies", freq_json},
                       {"codes", codes_json},
                       {"tree", tree_node_to_json(tree.root.get())},
                       {"steps", steps_json}});
    });

    // POST /api/v1/hexview
    server_->Post("/api/v1/hexview", [this](const httplib::Request& req, httplib::Response& res) {
        apply_security_headers(res, true);
        if (!check_same_origin(req, res) || !check_rate_limit(req, res)) {
            return;
        }
        if (!req.has_file("file")) {
            send_error_json(res, 400, ErrorCode::EmptyInput, "Missing 'file' upload");
            return;
        }
        const auto f = req.get_file_value("file");
        const std::size_t inspect_len = std::min<std::size_t>(f.content.size(), 512);
        const auto* ptr = reinterpret_cast<const uint8_t*>(f.content.data());

        json bytes_arr = json::array();
        for (std::size_t i = 0; i < inspect_len; ++i) {
            bytes_arr.push_back(ptr[i]);
        }

        send_json(res, 200,
                  json{{"fileSize", f.content.size()},
                       {"inspectedBytes", inspect_len},
                       {"bytes", bytes_arr},
                       {"fields", annotate_nzip_fields(ptr, f.content.size())}});
    });

    // GET /api/v1/history
    server_->Get("/api/v1/history", [this](const httplib::Request& req, httplib::Response& res) {
        apply_security_headers(res, true);
        std::size_t limit = 50;
        std::size_t offset = 0;
        if (req.has_param("limit")) {
            const long v = std::strtol(req.get_param_value("limit").c_str(), nullptr, 10);
            if (v > 0 && v <= 500) {
                limit = static_cast<std::size_t>(v);
            }
        }
        if (req.has_param("offset")) {
            const long v = std::strtol(req.get_param_value("offset").c_str(), nullptr, 10);
            if (v >= 0) {
                offset = static_cast<std::size_t>(v);
            }
        }

        const auto [items, total] = history_->list(limit, offset);
        json arr = json::array();
        for (const auto& e : items) {
            JobSnapshot snap;
            const bool downloadable =
                !e.job_id.empty() && jobs_->get_job(e.job_id, snap) && snap.state == JobState::Done &&
                !snap.result_path.empty();
            arr.push_back({{"id", e.id},
                           {"time", e.time},
                           {"op", e.op},
                           {"name", e.name},
                           {"originalSize", e.original_size},
                           {"compressedSize", e.compressed_size},
                           {"percentSaved", e.percent_saved},
                           {"ratio", e.ratio},
                           {"algo", e.algo},
                           {"durationMs", e.duration_ms},
                           {"download",
                            downloadable ? json("/api/v1/jobs/" + e.job_id + "/download")
                                         : json(nullptr)}});
        }
        send_json(res, 200, json{{"items", arr}, {"total", total}});
    });

    // DELETE /api/v1/history/{id}
    server_->Delete(R"(/api/v1/history/([a-zA-Z0-9_-]+))",
                    [this](const httplib::Request& req, httplib::Response& res) {
                        apply_security_headers(res, true);
                        if (!check_same_origin(req, res)) {
                            return;
                        }
                        const std::string id = req.matches[1].str();
                        if (!history_->remove(id)) {
                            send_error_json(res, 404, ErrorCode::FileNotFound,
                                            "History entry not found");
                            return;
                        }
                        send_json(res, 200, json{{"deleted", id}});
                    });

    // DELETE /api/v1/history
    server_->Delete("/api/v1/history", [this](const httplib::Request& req, httplib::Response& res) {
        apply_security_headers(res, true);
        if (!check_same_origin(req, res)) {
            return;
        }
        history_->clear();
        send_json(res, 200, json{{"cleared", true}});
    });

    // POST /api/v1/bench
    server_->Post("/api/v1/bench", [this](const httplib::Request& req, httplib::Response& res) {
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
            send_error_json(res, 413, ErrorCode::UploadTooLarge, "Upload exceeds limit");
            return;
        }

        auto dir_res = jobs_->allocate_job_dir();
        if (!dir_res.ok()) {
            send_error_json(res, 500, dir_res.error().code, dir_res.error().message);
            return;
        }
        const fs::path job_dir = dir_res.value().second;
        const fs::path bench_in = job_dir / "bench_input.bin";
        {
            std::ofstream out(bench_in, std::ios::binary | std::ios::trunc);
            if (!f.content.empty()) {
                out.write(f.content.data(), static_cast<std::streamsize>(f.content.size()));
            }
        }

        const auto rep = BenchmarkRunner::run_on_file(bench_in.string());
        std::error_code ec;
        fs::remove_all(job_dir, ec);

        json results_json = json::array();
        for (const auto& r : rep.results) {
            results_json.push_back({{"tool", r.tool},
                                    {"size", r.size},
                                    {"compressMs", r.compress_ms},
                                    {"decompressMs", r.decompress_ms}});
        }
        send_json(res, 200,
                  json{{"originalSize", rep.original_size},
                       {"results", results_json},
                       {"skipped", rep.skipped}});
    });

    // GET /api/v1/bench/corpus
    server_->Get("/api/v1/bench/corpus",
                 [this](const httplib::Request& req, httplib::Response& res) {
                     apply_security_headers(res, true);
                     if (!check_rate_limit(req, res)) {
                         return;
                     }
                     const auto rep = BenchmarkRunner::run_sample_corpus();
                     json corpora_json = json::array();
                     for (const auto& c : rep.corpora) {
                         json r_arr = json::array();
                         for (const auto& r : c.results) {
                             r_arr.push_back({{"tool", r.tool},
                                              {"size", r.size},
                                              {"compressMs", r.compress_ms},
                                              {"decompressMs", r.decompress_ms}});
                         }
                         corpora_json.push_back({{"name", c.name},
                                                 {"originalSize", c.original_size},
                                                 {"results", r_arr}});
                     }
                     send_json(res, 200,
                               json{{"corpora", corpora_json}, {"skipped", rep.skipped}});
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
