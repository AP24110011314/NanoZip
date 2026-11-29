#include "catch_amalgamated.hpp"
#include "nanozip/archive.hpp"
#include "nanozip/container.hpp"
#include "nanozip/crc32.hpp"
#include "nanozip/rle.hpp"

#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <unistd.h>
#include <vector>

namespace {

namespace fs = std::filesystem;

void write_bytes(const fs::path& p, const std::vector<uint8_t>& data) {
    fs::create_directories(p.parent_path());
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    REQUIRE(out.is_open());
    if (!data.empty()) {
        out.write(reinterpret_cast<const char*>(data.data()),
                  static_cast<std::streamsize>(data.size()));
    }
}

std::vector<uint8_t> read_bytes(const fs::path& p) {
    std::ifstream in(p, std::ios::binary | std::ios::ate);
    REQUIRE(in.is_open());
    const auto sz = in.tellg();
    in.seekg(0, std::ios::beg);
    std::vector<uint8_t> buf(static_cast<std::size_t>(sz));
    if (sz > 0) {
        in.read(reinterpret_cast<char*>(buf.data()), sz);
    }
    return buf;
}

void push_u16(std::vector<uint8_t>& dst, uint16_t v) {
    dst.push_back(static_cast<uint8_t>(v & 0xFFU));
    dst.push_back(static_cast<uint8_t>((v >> 8U) & 0xFFU));
}

void push_u32(std::vector<uint8_t>& dst, uint32_t v) {
    for (int i = 0; i < 4; ++i) {
        dst.push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xFFU));
    }
}

void push_u64(std::vector<uint8_t>& dst, uint64_t v) {
    for (int i = 0; i < 8; ++i) {
        dst.push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xFFULL));
    }
}

}  // namespace

TEST_CASE("RleCodec round-trips runs, literals, random data, and integrates with Container",
          "[rle]") {
    const std::vector<uint8_t> runs(500, 'X');
    const auto enc_runs = nanozip::RleCodec::encode(runs);
    REQUIRE(enc_runs.size() < 20);
    const auto dec_runs = nanozip::RleCodec::decode(enc_runs, 1024);
    REQUIRE(dec_runs.ok());
    REQUIRE(dec_runs.value() == runs);

    std::mt19937 rng(77);
    std::uniform_int_distribution<int> dist(0, 255);
    std::vector<uint8_t> rnd(8192);
    for (auto& b : rnd) {
        b = static_cast<uint8_t>(dist(rng));
    }
    const auto enc_rnd = nanozip::RleCodec::encode(rnd);
    const auto dec_rnd = nanozip::RleCodec::decode(enc_rnd, 16384);
    REQUIRE(dec_rnd.ok());
    REQUIRE(dec_rnd.value() == rnd);

    // Truncated & size-limit errors
    REQUIRE_FALSE(nanozip::RleCodec::decode({0x05, 'A'}, 100).ok());
    REQUIRE(nanozip::RleCodec::decode(enc_runs, 100).error().code == nanozip::ErrorCode::SizeLimit);

    // Container + RLE integration (multi-block sparse bitmap-like data)
    std::vector<uint8_t> sparse;
    for (int i = 0; i < 30; ++i) {
        sparse.insert(sparse.end(), 1000, static_cast<uint8_t>(i % 4));
        sparse.push_back(static_cast<uint8_t>('A' + (i % 10)));
    }
    nanozip::CompressOptions copts;
    copts.rle = true;
    copts.block_size = 4096;
    const auto nzip_rle = nanozip::Container::compress_bytes(sparse, copts);
    REQUIRE(nzip_rle.ok());
    REQUIRE((nzip_rle.value()[5] & nanozip::kFlagRle) != 0);
    REQUIRE(nzip_rle.value().size() < 1500);

    const auto restored = nanozip::Container::decompress_bytes(nzip_rle.value());
    REQUIRE(restored.ok());
    REQUIRE(restored.value() == sparse);
}

TEST_CASE("Archive path safety validation rejects traversal and absolute paths",
          "[archive][security]") {
    REQUIRE(nanozip::Archive::is_safe_relative_path("a/b/c.txt"));
    REQUIRE(nanozip::Archive::is_safe_relative_path("file with spaces.txt"));
    REQUIRE_FALSE(nanozip::Archive::is_safe_relative_path(""));
    REQUIRE_FALSE(nanozip::Archive::is_safe_relative_path("/etc/passwd"));
    REQUIRE_FALSE(nanozip::Archive::is_safe_relative_path("../etc/passwd"));
    REQUIRE_FALSE(nanozip::Archive::is_safe_relative_path("a/../../etc/passwd"));
    REQUIRE_FALSE(nanozip::Archive::is_safe_relative_path("C:foo.txt"));
    REQUIRE_FALSE(nanozip::Archive::is_safe_relative_path("a\\b.txt"));
}

TEST_CASE("Archive handles nested folders, empty dirs, unicode, spaces, duplicates, and collisions",
          "[archive]") {
    const fs::path root = fs::temp_directory_path() / "nanozip_phase6_archive_test";
    fs::remove_all(root);

    const fs::path src = root / "src_tree";
    const fs::path empty_dir = src / "empty_folder";
    const fs::path unicode_file = src / "café dir" / "file with spaces.txt";
    const fs::path nested_file = src / "a" / "b" / "c.bin";

    fs::create_directories(empty_dir);
    write_bytes(unicode_file, {'H', 'e', 'l', 'l', 'o', ' ', 'U', 'T', 'F', '8', '\n'});
    write_bytes(nested_file, std::vector<uint8_t>(2048, 0x33));

    const fs::path nzar = root / "tree.nzar";
    const auto c_res = nanozip::Archive::create_from_directory(src.string(), nzar.string());
    REQUIRE(c_res.ok());
    REQUIRE(c_res.value().file_count == 2);
    REQUIRE(c_res.value().dir_count >= 3);

    const auto listed = nanozip::Archive::list(nzar.string());
    REQUIRE(listed.ok());
    REQUIRE(listed.value().size() == c_res.value().entry_count);

    const fs::path dest = root / "extracted";
    const auto e_res = nanozip::Archive::extract(nzar.string(), dest.string());
    REQUIRE(e_res.ok());
    REQUIRE(fs::is_directory(dest / "empty_folder"));
    REQUIRE(read_bytes(dest / "café dir" / "file with spaces.txt") == read_bytes(unicode_file));
    REQUIRE(read_bytes(dest / "a" / "b" / "c.bin") == read_bytes(nested_file));

    // Collision policies: Skip and Rename
    write_bytes(dest / "café dir" / "file with spaces.txt", {'X'});
    nanozip::ArchiveExtractOptions skip_opts;
    skip_opts.on_conflict = nanozip::CollisionPolicy::Skip;
    REQUIRE(nanozip::Archive::extract(nzar.string(), dest.string(), skip_opts).ok());
    REQUIRE(read_bytes(dest / "café dir" / "file with spaces.txt") == std::vector<uint8_t>{'X'});

    nanozip::ArchiveExtractOptions ren_opts;
    ren_opts.on_conflict = nanozip::CollisionPolicy::Rename;
    REQUIRE(nanozip::Archive::extract(nzar.string(), dest.string(), ren_opts).ok());
    REQUIRE(fs::exists(dest / "café dir" / "file with spaces (1).txt"));

    // Duplicate input names deduplicated cleanly
    const fs::path dup1 = root / "d1" / "dup.txt";
    const fs::path dup2 = root / "d2" / "dup.txt";
    write_bytes(dup1, {'1'});
    write_bytes(dup2, {'2'});
    const fs::path dup_nzar = root / "dups.nzar";
    const auto dup_res = nanozip::Archive::create_from_inputs(
        {{dup1.string(), ""}, {dup2.string(), ""}}, dup_nzar.string());
    REQUIRE(dup_res.ok());
    const auto dup_list = nanozip::Archive::list(dup_nzar.string());
    REQUIRE(dup_list.ok());
    REQUIRE(dup_list.value().size() == 2);
    REQUIRE(dup_list.value()[0].path != dup_list.value()[1].path);

    fs::remove_all(root);
}

TEST_CASE("Archive rejects crafted traversal paths and symlink escapes", "[archive][security]") {
    const fs::path root = fs::temp_directory_path() / "nanozip_phase6_evil_test";
    fs::remove_all(root);
    fs::create_directories(root);

    // Craft a malicious .nzar containing "../../etc/passwd" with valid index CRC
    const std::string evil_path = "../../etc/passwd";
    const auto payload_nzip = nanozip::Container::compress_bytes({'p', 'w', 'n'}).value();

    std::vector<uint8_t> archive_buf;
    archive_buf.insert(archive_buf.end(), {'N', 'Z', 'A', 'R', 1, 0});
    push_u32(archive_buf, 1);  // entry_count = 1

    push_u16(archive_buf, static_cast<uint16_t>(evil_path.size()));
    archive_buf.insert(archive_buf.end(), evil_path.begin(), evil_path.end());
    archive_buf.push_back(0);
    push_u64(archive_buf, 0);
    push_u64(archive_buf, 3);
    push_u64(archive_buf, payload_nzip.size());
    const uint64_t offset = archive_buf.size();
    archive_buf.insert(archive_buf.end(), payload_nzip.begin(), payload_nzip.end());

    const uint64_t index_offset = archive_buf.size();
    std::vector<uint8_t> idx;
    push_u16(idx, static_cast<uint16_t>(evil_path.size()));
    idx.insert(idx.end(), evil_path.begin(), evil_path.end());
    idx.push_back(0);
    push_u64(idx, 0);
    push_u64(idx, 3);
    push_u64(idx, offset);
    push_u64(idx, payload_nzip.size());
    archive_buf.insert(archive_buf.end(), idx.begin(), idx.end());

    push_u64(archive_buf, index_offset);
    push_u32(archive_buf, nanozip::Crc32::compute(idx));
    archive_buf.insert(archive_buf.end(), {'N', 'Z', 'A', 'E'});

    const fs::path evil_nzar = root / "evil.nzar";
    write_bytes(evil_nzar, archive_buf);

    REQUIRE_FALSE(nanozip::Archive::list(evil_nzar.string()).ok());
    const auto ex_err = nanozip::Archive::extract(evil_nzar.string(), (root / "out").string());
    REQUIRE_FALSE(ex_err.ok());
    REQUIRE(ex_err.error().code == nanozip::ErrorCode::HeaderCorrupt);

    // Symlink escape inside destination dir
    const fs::path safe_src = root / "safe_src";
    write_bytes(safe_src / "sub" / "file.txt", {'o', 'k'});
    const fs::path safe_nzar = root / "safe.nzar";
    REQUIRE(nanozip::Archive::create_from_directory(safe_src.string(), safe_nzar.string()).ok());

    const fs::path outside = root / "outside";
    fs::create_directories(outside);
    const fs::path dest = root / "dest_symlink";
    fs::create_directories(dest);
    REQUIRE(::symlink(outside.c_str(), (dest / "sub").c_str()) == 0);

    const auto sym_err = nanozip::Archive::extract(safe_nzar.string(), dest.string());
    REQUIRE_FALSE(sym_err.ok());
    REQUIRE_FALSE(fs::exists(outside / "file.txt"));

    fs::remove_all(root);
}

TEST_CASE("Archive handles 10,000 tiny files cleanly", "[archive][scale]") {
    const fs::path root = fs::temp_directory_path() / "nanozip_phase6_10k_test";
    fs::remove_all(root);
    const fs::path src = root / "many";
    for (int i = 0; i < 10000; ++i) {
        const fs::path sub = src / ("b" + std::to_string(i / 500));
        fs::create_directories(sub);
        std::ofstream out(sub / ("f" + std::to_string(i) + ".txt"), std::ios::binary);
        out << "v=" << i;
    }

    const fs::path nzar = root / "many.nzar";
    const auto c_res = nanozip::Archive::create_from_directory(src.string(), nzar.string());
    REQUIRE(c_res.ok());
    REQUIRE(c_res.value().file_count == 10000);

    const fs::path dest = root / "restored";
    const auto e_res = nanozip::Archive::extract(nzar.string(), dest.string());
    REQUIRE(e_res.ok());
    REQUIRE(e_res.value().file_count == 10000);
    REQUIRE(read_bytes(dest / "b0" / "f0.txt") == std::vector<uint8_t>{'v', '=', '0'});
    REQUIRE(read_bytes(dest / "b19" / "f9999.txt") ==
            std::vector<uint8_t>{'v', '=', '9', '9', '9', '9'});

    fs::remove_all(root);
}
