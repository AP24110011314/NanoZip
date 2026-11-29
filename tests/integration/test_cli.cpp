#include "catch_amalgamated.hpp"
#include "json.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <sys/wait.h>
#include <vector>

namespace {

struct CmdOutput {
    int exit_code = -1;
    std::string stdout_str;
};

std::string shell_quote(const std::string& s) {
    std::string out = "'";
    for (char c : s) {
        if (c == '\'') {
            out += "'\\''";
        } else {
            out.push_back(c);
        }
    }
    out.push_back('\'');
    return out;
}

CmdOutput run_cli(const std::string& args, const std::string& stdin_data = "") {
    namespace fs = std::filesystem;
    const fs::path tmp_dir = fs::temp_directory_path();
    const fs::path out_file = tmp_dir / "nanozip_cli_test_stdout.txt";
    const fs::path in_file = tmp_dir / "nanozip_cli_test_stdin.txt";

    std::string cmd = shell_quote(NANOZIP_CLI_PATH) + " " + args + " > " + shell_quote(out_file.string()) + " 2>&1";
    if (!stdin_data.empty()) {
        std::ofstream inf(in_file, std::ios::binary | std::ios::trunc);
        inf << stdin_data;
        inf.close();
        cmd = shell_quote(NANOZIP_CLI_PATH) + " " + args + " < " + shell_quote(in_file.string()) +
              " > " + shell_quote(out_file.string()) + " 2>&1";
    }

    const int status = std::system(cmd.c_str());
    CmdOutput res;
    if (WIFEXITED(status)) {
        res.exit_code = WEXITSTATUS(status);
    }

    std::ifstream outf(out_file, std::ios::binary);
    std::ostringstream oss;
    oss << outf.rdbuf();
    res.stdout_str = oss.str();

    std::error_code ec;
    fs::remove(out_file, ec);
    fs::remove(in_file, ec);
    return res;
}

}  // namespace

TEST_CASE("CLI compress, verify, stats, decompress, codes, and tree end-to-end", "[cli][integration]") {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "nanozip_phase2_cli_test";
    fs::remove_all(dir);
    fs::create_directories(dir);

    const fs::path english_src = fs::path(NANOZIP_SOURCE_DIR) / "tests/data/english.txt";
    const fs::path brief_src = fs::path(NANOZIP_SOURCE_DIR) / "tests/data/brief_example.txt";
    const fs::path nzip_out = dir / "english.nzip";
    const fs::path restored = dir / "english_restored.txt";

    // compress
    const auto c_res =
        run_cli("compress " + shell_quote(english_src.string()) + " -o " + shell_quote(nzip_out.string()));
    REQUIRE(c_res.exit_code == 0);
    REQUIRE(c_res.stdout_str.find("Compressed ->") != std::string::npos);
    REQUIRE(fs::exists(nzip_out));

    // verify
    const auto v_res = run_cli("verify " + shell_quote(nzip_out.string()));
    REQUIRE(v_res.exit_code == 0);
    REQUIRE(v_res.stdout_str.find("OK:") != std::string::npos);

    // stats on .nzip
    const auto s_res = run_cli("stats " + shell_quote(nzip_out.string()));
    REQUIRE(s_res.exit_code == 0);
    REQUIRE(s_res.stdout_str.find("Archive Statistics:") != std::string::npos);

    // decompress
    const auto d_res =
        run_cli("decompress " + shell_quote(nzip_out.string()) + " -o " + shell_quote(restored.string()));
    REQUIRE(d_res.exit_code == 0);

    std::ifstream f_orig(english_src, std::ios::binary);
    std::ifstream f_rest(restored, std::ios::binary);
    std::ostringstream ss_orig, ss_rest;
    ss_orig << f_orig.rdbuf();
    ss_rest << f_rest.rdbuf();
    REQUIRE(ss_orig.str() == ss_rest.str());

    // codes --format json on brief_example.txt
    const auto codes_json = run_cli("codes " + shell_quote(brief_src.string()) + " --format json");
    REQUIRE(codes_json.exit_code == 0);
    const auto j = nlohmann::json::parse(codes_json.stdout_str);
    REQUIRE(j["size"] == 15);
    REQUIRE(j["unique"] == 5);
    REQUIRE(j["totalBits"] == 33);

    // tree on brief_example.txt
    const auto tree_res = run_cli("tree " + shell_quote(brief_src.string()));
    REQUIRE(tree_res.exit_code == 0);
    REQUIRE(tree_res.stdout_str.find("Huffman Tree") != std::string::npos);
    REQUIRE(tree_res.stdout_str.find("(w=15)") != std::string::npos);

    // bench on english.txt
    const auto bench_res = run_cli("bench " + shell_quote(english_src.string()));
    REQUIRE(bench_res.exit_code == 0);
    REQUIRE(bench_res.stdout_str.find("nanozip-huffman") != std::string::npos);

    // reserved port rejection
    const auto p5000 = run_cli("serve --port 5000");
    REQUIRE(p5000.exit_code != 0);
    REQUIRE(p5000.stdout_str.find("PORT_RESERVED") != std::string::npos);

    const auto p7000 = run_cli("serve --port 7000");
    REQUIRE(p7000.exit_code != 0);
    REQUIRE(p7000.stdout_str.find("PORT_RESERVED") != std::string::npos);

    // interactive menu option 5 (verify) then 8 (exit)
    const auto menu_res = run_cli("", "99\n5\n" + nzip_out.string() + "\n8\n");
    REQUIRE(menu_res.exit_code == 0);
    REQUIRE(menu_res.stdout_str.find("NANOZIP") != std::string::npos);
    REQUIRE(menu_res.stdout_str.find("OK:") != std::string::npos);
    REQUIRE(menu_res.stdout_str.find("Goodbye.") != std::string::npos);

    // missing file error
    const auto miss_res = run_cli("compress " + shell_quote((dir / "nope.txt").string()));
    REQUIRE(miss_res.exit_code != 0);
    REQUIRE(miss_res.stdout_str.find("FILE_NOT_FOUND") != std::string::npos);

    // stdin -> stdout pipe round-trip (compress - -o - | decompress - -o -)
    const fs::path pipe_restored = dir / "pipe_restored.txt";
    const std::string pipe_cmd = "cat " + shell_quote(english_src.string()) + " | " +
                                 shell_quote(NANOZIP_CLI_PATH) + " compress - --threads 2 | " +
                                 shell_quote(NANOZIP_CLI_PATH) + " decompress - -o " +
                                 shell_quote(pipe_restored.string());
    REQUIRE(std::system(pipe_cmd.c_str()) == 0);
    std::ifstream f_pipe(pipe_restored, std::ios::binary);
    std::ostringstream ss_pipe;
    ss_pipe << f_pipe.rdbuf();
    REQUIRE(ss_pipe.str() == ss_orig.str());

    // Phase 6: directory -> .nzar -> list -> extract -> verify identical
    const fs::path arc_src = dir / "arc_src";
    const fs::path arc_out = dir / "arc.nzar";
    const fs::path arc_dest = dir / "arc_dest";
    fs::create_directories(arc_src / "nested");
    {
        std::ofstream f1(arc_src / "a.txt", std::ios::binary);
        f1 << "Alpha file content\n";
        std::ofstream f2(arc_src / "nested" / "b.txt", std::ios::binary);
        f2 << std::string(500, 'R');
    }
    const auto ac_res = run_cli("compress " + shell_quote(arc_src.string()) + " -o " +
                                shell_quote(arc_out.string()) + " --rle");
    REQUIRE(ac_res.exit_code == 0);
    REQUIRE(ac_res.stdout_str.find("Archived ->") != std::string::npos);

    const auto al_res = run_cli("list " + shell_quote(arc_out.string()));
    REQUIRE(al_res.exit_code == 0);
    REQUIRE(al_res.stdout_str.find("nested/b.txt") != std::string::npos);

    const auto ax_res = run_cli("extract " + shell_quote(arc_out.string()) + " -o " +
                                shell_quote(arc_dest.string()));
    REQUIRE(ax_res.exit_code == 0);
    std::ifstream fx(arc_dest / "nested" / "b.txt", std::ios::binary);
    std::ostringstream ss_fx;
    ss_fx << fx.rdbuf();
    REQUIRE(ss_fx.str() == std::string(500, 'R'));

    // Phase 7: lz77h, auto, password encryption, wrong password rejection, and adaptive demo
    const fs::path enc_out = dir / "enc.nzip";
    const fs::path enc_rest = dir / "enc_restored.txt";
    const auto p7_comp =
        run_cli("compress " + shell_quote(english_src.string()) + " -o " +
                shell_quote(enc_out.string()) + " --algo lz77h --password " +
                shell_quote("cli-pass-7"));
    REQUIRE(p7_comp.exit_code == 0);
    REQUIRE(p7_comp.stdout_str.find("Encrypted       : yes") != std::string::npos);

    const auto p7_bad_dec =
        run_cli("decompress " + shell_quote(enc_out.string()) + " -o " +
                shell_quote(enc_rest.string()) + " --password wrong");
    REQUIRE(p7_bad_dec.exit_code != 0);
    REQUIRE(p7_bad_dec.stdout_str.find("BAD_PASSWORD") != std::string::npos);

    const auto p7_good_ver =
        run_cli("verify " + shell_quote(enc_out.string()) + " --password " +
                shell_quote("cli-pass-7"));
    REQUIRE(p7_good_ver.exit_code == 0);
    REQUIRE(p7_good_ver.stdout_str.find("OK:") != std::string::npos);

    const auto p7_good_dec =
        run_cli("decompress " + shell_quote(enc_out.string()) + " -o " +
                shell_quote(enc_rest.string()) + " --password " + shell_quote("cli-pass-7"));
    REQUIRE(p7_good_dec.exit_code == 0);
    std::ifstream f_enc_rest(enc_rest, std::ios::binary);
    std::ostringstream ss_enc_rest;
    ss_enc_rest << f_enc_rest.rdbuf();
    REQUIRE(ss_enc_rest.str() == ss_orig.str());

    const auto p7_auto =
        run_cli("compress " + shell_quote(english_src.string()) + " -o " +
                shell_quote((dir / "auto.nzip").string()) + " --algo auto");
    REQUIRE(p7_auto.exit_code == 0);

    const auto p7_adaptive = run_cli("adaptive " + shell_quote(english_src.string()));
    REQUIRE(p7_adaptive.exit_code == 0);
    REQUIRE(p7_adaptive.stdout_str.find("VERIFIED OK") != std::string::npos);

    fs::remove_all(dir);
}
