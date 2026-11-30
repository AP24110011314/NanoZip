#include "catch_amalgamated.hpp"
#include "httplib.h"
#include "json.hpp"
#include "nanozip/container.hpp"
#include "server/http_server.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

namespace {

using json = nlohmann::json;
namespace fs = std::filesystem;

std::string poll_job_terminal_body(httplib::Client& client, const std::string& job_id) {
    for (int i = 0; i < 200; ++i) {
        const auto res = client.Get("/api/v1/jobs/" + job_id);
        if (!res || res->status != 200) {
            return "";
        }
        const auto j = json::parse(res->body, nullptr, false);
        if (j.is_discarded() || !j.contains("state")) {
            return "";
        }
        const std::string st = j.at("state").get<std::string>();
        if (st == "done" || st == "failed" || st == "cancelled") {
            return res->body;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
    return "";
}

std::string wait_for_job_done(httplib::Client& client, const std::string& job_id) {
    const std::string body = poll_job_terminal_body(client, job_id);
    REQUIRE_FALSE(body.empty());
    return body;
}

}  // namespace

TEST_CASE("Server rejects reserved ports 5000 and 7000 and falls back on busy port",
          "[api][port]") {
    const fs::path home = fs::temp_directory_path() / "nanozip_api_port_test";
    fs::remove_all(home);

    for (int reserved : {5000, 7000}) {
        nanozip::server::ServerConfig cfg;
        cfg.port = reserved;
        cfg.home_dir = home.string();
        cfg.rate_limit_per_min = 0;
        nanozip::server::HttpServer srv(cfg);
        const auto err = srv.bind();
        REQUIRE_FALSE(err.ok());
        REQUIRE(err.code == nanozip::ErrorCode::PortReserved);
    }

    // Bind server A on ephemeral port, then bind server B requesting server A's port -> falls back
    nanozip::server::ServerConfig cfg_a;
    cfg_a.port = 0;
    cfg_a.home_dir = (home / "a").string();
    cfg_a.rate_limit_per_min = 0;
    nanozip::server::HttpServer srv_a(cfg_a);
    REQUIRE(srv_a.bind().ok());
    srv_a.start_async();

    nanozip::server::ServerConfig cfg_b;
    cfg_b.port = srv_a.actual_port();
    cfg_b.home_dir = (home / "b").string();
    cfg_b.rate_limit_per_min = 0;
    nanozip::server::HttpServer srv_b(cfg_b);
    REQUIRE(srv_b.bind().ok());
    REQUIRE(srv_b.actual_port() > srv_a.actual_port());
    REQUIRE(srv_b.actual_port() != 5000);
    REQUIRE(srv_b.actual_port() != 7000);

    srv_b.stop();
    srv_a.stop();
    fs::remove_all(home);
}

TEST_CASE("API contract tests across health, config, estimate, compress, SSE, verify, decompress",
          "[api][integration]") {
    const fs::path home = fs::temp_directory_path() / "nanozip_api_contract_test";
    fs::remove_all(home);
    // Create leftover temp dir to test startup sweep
    fs::create_directories(home / "tmp" / "stale_leftover");
    {
        std::ofstream stale(home / "tmp" / "stale_leftover" / "old.bin");
        stale << "junk";
    }

    nanozip::server::ServerConfig cfg;
    cfg.port = 0;
    cfg.home_dir = home.string();
    cfg.max_upload_mb = 1;  // 1 MiB cap for testing 413
    cfg.rate_limit_per_min = 0;
    nanozip::server::HttpServer srv(cfg);
    REQUIRE(srv.bind().ok());
    REQUIRE_FALSE(fs::exists(home / "tmp" / "stale_leftover"));
    srv.start_async();

    httplib::Client client("127.0.0.1", srv.actual_port());

    // Static page + security headers
    const auto home_res = client.Get("/");
    REQUIRE(home_res);
    REQUIRE(home_res->status == 200);
    REQUIRE(home_res->body.find("NanoZip") != std::string::npos);
    REQUIRE(home_res->has_header("Content-Security-Policy"));
    REQUIRE(home_res->get_header_value("X-Content-Type-Options") == "nosniff");
    REQUIRE(home_res->get_header_value("X-Frame-Options") == "DENY");

    // Traversal blocked
    const auto trav_res = client.Get("/css/../../CMakeLists.txt");
    REQUIRE(trav_res);
    REQUIRE((trav_res->status == 403 || trav_res->status == 404));

    // Health & Config
    const auto health = client.Get("/api/v1/health");
    REQUIRE(health);
    REQUIRE(health->status == 200);
    const auto hj = json::parse(health->body);
    REQUIRE(hj["status"] == "ok");
    REQUIRE(hj["app"] == "NanoZip");
    REQUIRE(hj["port"] == srv.actual_port());

    const auto config_res = client.Get("/api/v1/config");
    REQUIRE(config_res);
    REQUIRE(config_res->status == 200);
    const auto cj = json::parse(config_res->body);
    REQUIRE(cj["maxUploadMB"] == 1);

    // Estimate happy path & missing field (400)
    std::string sample_text;
    for (int i = 0; i < 12; ++i) {
        sample_text +=
            "NanoZip API contract test text with repeated words and Huffman coding efficiency.\n";
    }
    httplib::MultipartFormDataItems est_items = {
        {"file", sample_text, "notes.txt", "text/plain"},
    };
    const auto est_res = client.Post("/api/v1/estimate", est_items);
    REQUIRE(est_res);
    REQUIRE(est_res->status == 200);
    const auto ej = json::parse(est_res->body);
    REQUIRE(ej["originalSize"] == sample_text.size());
    REQUIRE(ej["estimatedSize"].get<uint64_t>() < sample_text.size());
    REQUIRE(ej["willUseStored"] == false);

    const auto est_bad = client.Post("/api/v1/estimate", httplib::MultipartFormDataItems{});
    REQUIRE(est_bad);
    REQUIRE(est_bad->status == 400);

    // Compress -> SSE events -> download -> verify -> decompress
    httplib::MultipartFormDataItems comp_items = {
        {"file", sample_text, "<script>notes</script>.txt", "text/plain"},
        {"algo", "huffman", "", ""},
        {"blockKB", "64", "", ""},
    };
    const auto comp_res = client.Post("/api/v1/compress", comp_items);
    REQUIRE(comp_res);
    REQUIRE(comp_res->status == 202);
    const auto comp_j = json::parse(comp_res->body);
    const std::string job_id = comp_j.at("jobId").get<std::string>();

    // Read SSE stream until done
    std::string sse_body;
    const auto sse_res = client.Get(comp_j.at("events").get<std::string>());
    REQUIRE(sse_res);
    REQUIRE(sse_res->status == 200);
    REQUIRE(sse_res->body.find("event: done") != std::string::npos);

    const auto job_body = wait_for_job_done(client, job_id);
    const auto job_j = json::parse(job_body);
    REQUIRE(job_j["state"] == "done");
    REQUIRE(job_j["stats"]["originalSize"] == sample_text.size());
    REQUIRE(job_j["stats"]["compressedSize"].get<uint64_t>() < sample_text.size());

    const auto dl_res = client.Get(job_j["download"].get<std::string>());
    REQUIRE(dl_res);
    REQUIRE(dl_res->status == 200);
    REQUIRE(dl_res->get_header_value("Cache-Control") == "no-store");
    const std::string nzip_bytes = dl_res->body;

    // Downloaded .nzip must decompress identically in core library (matches CLI)
    const std::vector<uint8_t> nzip_vec(nzip_bytes.begin(), nzip_bytes.end());
    const auto core_dec = nanozip::Container::decompress_bytes(nzip_vec);
    REQUIRE(core_dec.ok());
    REQUIRE(std::string(core_dec.value().begin(), core_dec.value().end()) == sample_text);

    // Verify endpoint on valid & corrupt .nzip (422)
    httplib::MultipartFormDataItems ver_items = {
        {"file", nzip_bytes, "notes.nzip", "application/octet-stream"},
    };
    const auto ver_ok = client.Post("/api/v1/verify", ver_items);
    REQUIRE(ver_ok);
    REQUIRE(ver_ok->status == 200);
    REQUIRE(json::parse(ver_ok->body)["valid"] == true);

    httplib::MultipartFormDataItems ver_bad_items = {
        {"file", "NOT_A_VALID_NZIP_FILE", "bad.nzip", "application/octet-stream"},
    };
    const auto ver_bad = client.Post("/api/v1/verify", ver_bad_items);
    REQUIRE(ver_bad);
    REQUIRE(ver_bad->status == 422);
    REQUIRE(json::parse(ver_bad->body)["error"]["name"] == "BAD_MAGIC");

    // Decompress endpoint
    httplib::MultipartFormDataItems dec_items = {
        {"file", nzip_bytes, "notes.nzip", "application/octet-stream"},
    };
    const auto dec_res = client.Post("/api/v1/decompress", dec_items);
    REQUIRE(dec_res);
    REQUIRE(dec_res->status == 202);
    const std::string dec_id = json::parse(dec_res->body).at("jobId").get<std::string>();
    const auto dec_job = json::parse(wait_for_job_done(client, dec_id));
    REQUIRE(dec_job["state"] == "done");
    const auto dec_dl = client.Get(dec_job["download"].get<std::string>());
    REQUIRE(dec_dl);
    REQUIRE(dec_dl->status == 200);
    REQUIRE(dec_dl->body == sample_text);

    // Unknown job -> 404
    const auto missing_job = client.Get("/api/v1/jobs/00000000000000000000000000000000");
    REQUIRE(missing_job);
    REQUIRE(missing_job->status == 404);

    // Oversized upload -> 413
    std::string too_big(1024 * 1024 + 1024, 'A');
    httplib::MultipartFormDataItems big_items = {
        {"file", too_big, "big.bin", "application/octet-stream"},
    };
    const auto big_res = client.Post("/api/v1/compress", big_items);
    REQUIRE(big_res);
    REQUIRE(big_res->status == 413);

    // Cross-origin POST -> 403
    httplib::Headers evil_headers = {{"Origin", "http://evil.example"}};
    const auto csrf_res = client.Post("/api/v1/estimate", evil_headers, est_items);
    REQUIRE(csrf_res);
    REQUIRE(csrf_res->status == 403);

    // Cancel / DELETE cleans up
    const auto del_res = client.Delete("/api/v1/jobs/" + job_id);
    REQUIRE(del_res);
    REQUIRE(del_res->status == 200);
    REQUIRE_FALSE(fs::exists(home / "tmp" / job_id));

    srv.stop();
    fs::remove_all(home);
}

TEST_CASE("Server handles 4 concurrent compress jobs and rate limiting", "[api][concurrency]") {
    const fs::path home = fs::temp_directory_path() / "nanozip_api_conc_test";
    fs::remove_all(home);

    nanozip::server::ServerConfig cfg;
    cfg.port = 0;
    cfg.home_dir = home.string();
    cfg.max_concurrent_jobs = 4;
    cfg.rate_limit_per_min = 0;
    nanozip::server::HttpServer srv(cfg);
    REQUIRE(srv.bind().ok());
    srv.start_async();

    const int port = srv.actual_port();
    std::vector<std::thread> workers;
    std::atomic<int> successes{0};

    for (int t = 0; t < 4; ++t) {
        workers.emplace_back([port, t, &successes]() {
            httplib::Client c("127.0.0.1", port);
            std::string payload;
            for (int k = 0; k < 200; ++k) {
                payload += "Concurrent NanoZip payload block " + std::to_string(t) + "\n";
            }
            httplib::MultipartFormDataItems items = {
                {"file", payload, "worker_" + std::to_string(t) + ".txt", "text/plain"},
            };
            const auto r = c.Post("/api/v1/compress", items);
            if (!r || r->status != 202) {
                return;
            }
            const std::string jid = json::parse(r->body).at("jobId").get<std::string>();
            const std::string done_body = poll_job_terminal_body(c, jid);
            if (done_body.empty()) {
                return;
            }
            const auto done_json = json::parse(done_body);
            if (done_json["state"] != "done") {
                return;
            }
            const auto dl = c.Get(done_json["download"].get<std::string>());
            if (!dl || dl->status != 200) {
                return;
            }
            const std::vector<uint8_t> nz(dl->body.begin(), dl->body.end());
            const auto dec = nanozip::Container::decompress_bytes(nz);
            if (dec.ok() && std::string(dec.value().begin(), dec.value().end()) == payload) {
                ++successes;
            }
        });
    }

    for (auto& w : workers) {
        w.join();
    }
    REQUIRE(successes.load() == 4);
    srv.stop();

    // Verify rate limiter returns 429 when configured
    nanozip::server::ServerConfig rcfg;
    rcfg.port = 0;
    rcfg.home_dir = (home / "rl").string();
    rcfg.rate_limit_per_min = 2;
    nanozip::server::HttpServer rsrv(rcfg);
    REQUIRE(rsrv.bind().ok());
    rsrv.start_async();

    httplib::Client rc("127.0.0.1", rsrv.actual_port());
    httplib::MultipartFormDataItems est = {{"text", "AAAAABBBBCCCDDE", "", ""}};
    REQUIRE(rc.Post("/api/v1/estimate", est)->status == 200);
    REQUIRE(rc.Post("/api/v1/estimate", est)->status == 200);
    REQUIRE(rc.Post("/api/v1/estimate", est)->status == 429);

    rsrv.stop();
    fs::remove_all(home);
}

TEST_CASE("Phase 5 analyze, hexview, history, benchmark, and static UI routes",
          "[api][phase5]") {
    const fs::path home = fs::temp_directory_path() / "nanozip_api_phase5_test";
    fs::remove_all(home);

    nanozip::server::ServerConfig cfg;
    cfg.port = 0;
    cfg.home_dir = home.string();
    cfg.rate_limit_per_min = 0;
    nanozip::server::HttpServer srv(cfg);
    REQUIRE(srv.bind().ok());
    srv.start_async();

    httplib::Client client("127.0.0.1", srv.actual_port());

    // All HTML routes return 200
    for (const char* path : {"/", "/analyze", "/history", "/benchmark", "/learn"}) {
        const auto page = client.Get(path);
        REQUIRE(page);
        REQUIRE(page->status == 200);
        REQUIRE(page->body.find("NanoZip") != std::string::npos);
    }

    // Analyze brief example AAAAABBBBCCCDDE
    const auto an_res =
        client.Post("/api/v1/analyze", httplib::MultipartFormDataItems{{"text", "AAAAABBBBCCCDDE", "", ""}});
    REQUIRE(an_res);
    REQUIRE(an_res->status == 200);
    const auto aj = json::parse(an_res->body);
    REQUIRE(aj["size"] == 15);
    REQUIRE(aj["unique"] == 5);
    REQUIRE(aj["totalBits"] == 33);
    REQUIRE(aj["steps"].size() == 4);
    REQUIRE(aj["tree"]["weight"] == 15);
    REQUIRE(aj["codes"].size() == 5);
    REQUIRE(aj["codes"][0]["char"] == "A");
    REQUIRE(aj["codes"][0]["code"] == "00");

    // Analyze missing field -> 400
    REQUIRE(client.Post("/api/v1/analyze", httplib::MultipartFormDataItems{})->status == 400);

    // Hexview on compressed .nzip
    const auto nzip_bytes =
        nanozip::Container::compress_bytes(std::vector<uint8_t>(200, 'A')).value();
    const std::string nzip_str(nzip_bytes.begin(), nzip_bytes.end());
    const auto hex_res = client.Post(
        "/api/v1/hexview",
        httplib::MultipartFormDataItems{{"file", nzip_str, "test.nzip", "application/octet-stream"}});
    REQUIRE(hex_res);
    REQUIRE(hex_res->status == 200);
    const auto hj = json::parse(hex_res->body);
    REQUIRE(hj["fields"][0]["name"] == "magic");
    REQUIRE(hj["fields"][0]["value"] == "NZIP");

    // Compress a file -> verify history records it -> delete one -> clear
    const std::string text(400, 'H');
    const auto comp = client.Post(
        "/api/v1/compress",
        httplib::MultipartFormDataItems{{"file", text, "hist_sample.txt", "text/plain"}});
    REQUIRE(comp);
    REQUIRE(comp->status == 202);
    const std::string jid = json::parse(comp->body).at("jobId").get<std::string>();
    REQUIRE(json::parse(wait_for_job_done(client, jid))["state"] == "done");

    const auto hist1 = client.Get("/api/v1/history");
    REQUIRE(hist1);
    REQUIRE(hist1->status == 200);
    const auto h1j = json::parse(hist1->body);
    REQUIRE(h1j["total"] >= 1);
    const std::string entry_id = h1j["items"][0]["id"].get<std::string>();
    REQUIRE(h1j["items"][0]["name"] == "hist_sample.txt");

    REQUIRE(client.Delete("/api/v1/history/" + entry_id)->status == 200);
    REQUIRE(client.Delete("/api/v1/history")->status == 200);
    const auto hist2 = json::parse(client.Get("/api/v1/history")->body);
    REQUIRE(hist2["total"] == 0);

    // Benchmark upload + sample corpus (handles missing tools gracefully)
    const std::string bench_txt =
        "Benchmark sample text repeated to test NanoZip vs gzip/zip/bzip2/xz. ";
    std::string bench_big;
    for (int i = 0; i < 60; ++i) {
        bench_big += bench_txt;
    }
    const auto b_res = client.Post(
        "/api/v1/bench",
        httplib::MultipartFormDataItems{{"file", bench_big, "bench.txt", "text/plain"}});
    REQUIRE(b_res);
    REQUIRE(b_res->status == 200);
    const auto bj = json::parse(b_res->body);
    REQUIRE(bj["results"].size() >= 1);
    REQUIRE(bj["results"][0]["tool"] == "nanozip-huffman");

    const auto corp_res = client.Get("/api/v1/bench/corpus");
    REQUIRE(corp_res);
    REQUIRE(corp_res->status == 200);
    const auto cj = json::parse(corp_res->body);
    REQUIRE(cj["corpora"].size() == 4);

    // Phase 6: multi-file /archive, /archive/list, /archive/extract, and RLE compress
    httplib::MultipartFormDataItems arc_items = {
        {"file", "First archive file content\n", "one.txt", "text/plain"},
        {"file", std::string(400, 'Z'), "two.bin", "application/octet-stream"},
    };
    const auto arc_res = client.Post("/api/v1/archive", arc_items);
    REQUIRE(arc_res);
    REQUIRE(arc_res->status == 202);
    const std::string arc_jid = json::parse(arc_res->body).at("jobId").get<std::string>();
    const auto arc_job = json::parse(wait_for_job_done(client, arc_jid));
    REQUIRE(arc_job["state"] == "done");

    const auto arc_dl = client.Get(arc_job["download"].get<std::string>());
    REQUIRE(arc_dl);
    REQUIRE(arc_dl->status == 200);

    const auto list_res = client.Post(
        "/api/v1/archive/list",
        httplib::MultipartFormDataItems{
            {"file", arc_dl->body, "bundle.nzar", "application/octet-stream"}});
    REQUIRE(list_res);
    REQUIRE(list_res->status == 200);
    const auto lj = json::parse(list_res->body);
    REQUIRE(lj["entryCount"] == 2);

    const auto ex_res = client.Post(
        "/api/v1/archive/extract",
        httplib::MultipartFormDataItems{
            {"file", arc_dl->body, "bundle.nzar", "application/octet-stream"},
            {"entry", "two.bin", "", ""}});
    REQUIRE(ex_res);
    REQUIRE(ex_res->status == 200);
    REQUIRE(ex_res->body == std::string(400, 'Z'));

    // RLE compress endpoint
    const auto rle_res = client.Post(
        "/api/v1/compress",
        httplib::MultipartFormDataItems{
            {"file", std::string(1000, 'Q'), "runs.bin", "application/octet-stream"},
            {"rle", "true", "", ""}});
    REQUIRE(rle_res);
    REQUIRE(rle_res->status == 202);
    const std::string rle_jid = json::parse(rle_res->body).at("jobId").get<std::string>();
    REQUIRE(json::parse(wait_for_job_done(client, rle_jid))["state"] == "done");

    // Phase 7: lz77h estimate/compress + password-encrypted compress -> wrong/right decrypt + verify
    const std::string p7_text =
        "NanoZip Phase 7 encrypted LZ77+Huffman API test string repeated several times! "
        "NanoZip Phase 7 encrypted LZ77+Huffman API test string repeated several times! ";
    const auto p7_est = client.Post(
        "/api/v1/estimate",
        httplib::MultipartFormDataItems{{"text", p7_text, "", ""}, {"algo", "lz77h", "", ""}});
    REQUIRE(p7_est);
    REQUIRE(p7_est->status == 200);

    const auto p7_comp = client.Post(
        "/api/v1/compress",
        httplib::MultipartFormDataItems{
            {"file", p7_text, "secret.txt", "text/plain"},
            {"algo", "lz77h", "", ""},
            {"password", "api-pass-7", "", ""}});
    REQUIRE(p7_comp);
    REQUIRE(p7_comp->status == 202);
    const std::string p7_jid = json::parse(p7_comp->body).at("jobId").get<std::string>();
    const auto p7_job = json::parse(wait_for_job_done(client, p7_jid));
    REQUIRE(p7_job["state"] == "done");
    REQUIRE(p7_job["stats"]["encrypted"] == true);

    const auto p7_dl = client.Get(p7_job["download"].get<std::string>());
    REQUIRE(p7_dl);
    REQUIRE(p7_dl->status == 200);

    const auto p7_ver_bad = client.Post(
        "/api/v1/verify",
        httplib::MultipartFormDataItems{
            {"file", p7_dl->body, "secret.txt.nzip", "application/octet-stream"},
            {"password", "wrong-pw", "", ""}});
    REQUIRE(p7_ver_bad);
    REQUIRE(p7_ver_bad->status == 422);
    REQUIRE(json::parse(p7_ver_bad->body)["error"]["code"] == 3002);
    REQUIRE(json::parse(p7_ver_bad->body)["error"]["name"] == "BAD_PASSWORD");

    const auto p7_ver_ok = client.Post(
        "/api/v1/verify",
        httplib::MultipartFormDataItems{
            {"file", p7_dl->body, "secret.txt.nzip", "application/octet-stream"},
            {"password", "api-pass-7", "", ""}});
    REQUIRE(p7_ver_ok);
    REQUIRE(p7_ver_ok->status == 200);
    REQUIRE(json::parse(p7_ver_ok->body)["valid"] == true);

    const auto p7_dec = client.Post(
        "/api/v1/decompress",
        httplib::MultipartFormDataItems{
            {"file", p7_dl->body, "secret.txt.nzip", "application/octet-stream"},
            {"password", "api-pass-7", "", ""}});
    REQUIRE(p7_dec);
    REQUIRE(p7_dec->status == 202);
    const std::string p7_djid = json::parse(p7_dec->body).at("jobId").get<std::string>();
    const auto p7_djob = json::parse(wait_for_job_done(client, p7_djid));
    REQUIRE(p7_djob["state"] == "done");
    const auto p7_rest = client.Get(p7_djob["download"].get<std::string>());
    REQUIRE(p7_rest);
    REQUIRE(p7_rest->body == p7_text);

    // Loopback-bound server rejects non-loopback LAN Origin headers (403)
    httplib::Headers bad_origin_hdrs = {
        {"Origin", "http://192.168.1.50:" + std::to_string(srv.actual_port())},
    };
    const auto lan_rej = client.Post(
        "/api/v1/estimate", bad_origin_hdrs,
        httplib::MultipartFormDataItems{{"text", "AAAAABBBBCCCDDE", "", ""}});
    REQUIRE(lan_rej);
    REQUIRE(lan_rej->status == 403);

    srv.stop();
    fs::remove_all(home);
}

TEST_CASE("Reverse proxy trust_proxy honors rightmost X-Forwarded-For and X-Forwarded-Host",
          "[api][proxy]") {
    const fs::path home = fs::temp_directory_path() / "nanozip_api_proxy_test";
    fs::remove_all(home);

    nanozip::server::ServerConfig cfg;
    cfg.host = "0.0.0.0";
    cfg.port = 0;
    cfg.home_dir = home.string();
    cfg.web_dir = std::string(NANOZIP_SOURCE_DIR) + "/web";
    cfg.log_level = nanozip::server::LogLevel::Error;
    cfg.rate_limit_per_min = 1;
    cfg.trust_proxy = true;

    nanozip::server::HttpServer srv(cfg);
    REQUIRE(srv.bind().ok());
    srv.start_async();

    httplib::Client client("127.0.0.1", srv.actual_port());
    client.set_read_timeout(10, 0);

    // Client 1 behind proxy succeeds on first POST with X-Forwarded-Host matching Origin
    httplib::Headers c1_hdrs = {
        {"Origin", "https://nanozip.example.com"},
        {"X-Forwarded-Host", "nanozip.example.com"},
        {"X-Forwarded-For", "198.51.100.99, 203.0.113.10"},
    };
    const auto r1 = client.Post("/api/v1/estimate", c1_hdrs,
                                httplib::MultipartFormDataItems{{"text", "AAAAABBBB", "", ""}});
    REQUIRE(r1);
    REQUIRE(r1->status == 200);

    // Same rightmost X-Forwarded-For IP hits rate limit (429) even if spoofed earlier hop changes
    httplib::Headers c1_spoof = {
        {"Origin", "https://nanozip.example.com"},
        {"X-Forwarded-Host", "nanozip.example.com"},
        {"X-Forwarded-For", "192.0.2.55, 203.0.113.10"},
    };
    const auto r2 = client.Post("/api/v1/estimate", c1_spoof,
                                httplib::MultipartFormDataItems{{"text", "AAAAABBBB", "", ""}});
    REQUIRE(r2);
    REQUIRE(r2->status == 429);

    // Different rightmost X-Forwarded-For IP gets its own bucket (200)
    httplib::Headers c2_hdrs = {
        {"Origin", "https://nanozip.example.com"},
        {"X-Forwarded-Host", "nanozip.example.com"},
        {"X-Forwarded-For", "203.0.113.20"},
    };
    const auto r3 = client.Post("/api/v1/estimate", c2_hdrs,
                                httplib::MultipartFormDataItems{{"text", "AAAAABBBB", "", ""}});
    REQUIRE(r3);
    REQUIRE(r3->status == 200);

    srv.stop();
    fs::remove_all(home);
}
