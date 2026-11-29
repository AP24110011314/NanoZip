#include "nanozip/archive.hpp"

#include "nanozip/crc32.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <sys/stat.h>
#include <sys/time.h>
#include <unordered_set>

namespace nanozip {

namespace fs = std::filesystem;

namespace {

constexpr uint8_t kNzarMagic[4] = {'N', 'Z', 'A', 'R'};
constexpr uint8_t kNzaeFooter[4] = {'N', 'Z', 'A', 'E'};

void put_u16_le(std::vector<uint8_t>& dst, uint16_t v) {
    dst.push_back(static_cast<uint8_t>(v & 0xFFU));
    dst.push_back(static_cast<uint8_t>((v >> 8U) & 0xFFU));
}

void put_u32_le(std::vector<uint8_t>& dst, uint32_t v) {
    for (int i = 0; i < 4; ++i) {
        dst.push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xFFU));
    }
}

void put_u64_le(std::vector<uint8_t>& dst, uint64_t v) {
    for (int i = 0; i < 8; ++i) {
        dst.push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xFFULL));
    }
}

uint16_t get_u16_le(const uint8_t* p) noexcept {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8U);
}

uint32_t get_u32_le(const uint8_t* p) noexcept {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8U) |
           (static_cast<uint32_t>(p[2]) << 16U) | (static_cast<uint32_t>(p[3]) << 24U);
}

uint64_t get_u64_le(const uint8_t* p) noexcept {
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) {
        v |= static_cast<uint64_t>(p[i]) << (8 * i);
    }
    return v;
}

uint64_t get_mtime_seconds(const fs::path& p) {
    struct stat st{};
    if (::lstat(p.c_str(), &st) == 0 && st.st_mtime >= 0) {
        return static_cast<uint64_t>(st.st_mtime);
    }
    return 0;
}

void set_mtime_seconds(const fs::path& p, uint64_t mtime_sec) {
    if (mtime_sec == 0) {
        return;
    }
    struct timeval tv[2]{};
    tv[0].tv_sec = static_cast<time_t>(mtime_sec);
    tv[1].tv_sec = static_cast<time_t>(mtime_sec);
    ::utimes(p.c_str(), tv);
}

Result<std::vector<NzarEntry>> read_archive_index(std::istream& in, uint64_t file_size) {
    if (file_size < Archive::kHeaderBytes + Archive::kFooterBytes) {
        return Result<std::vector<NzarEntry>>::failure(
            ErrorCode::Truncated, "File is too small to be a .nzar archive");
    }

    uint8_t hdr[Archive::kHeaderBytes]{};
    in.seekg(0, std::ios::beg);
    if (!in.read(reinterpret_cast<char*>(hdr), Archive::kHeaderBytes)) {
        return Result<std::vector<NzarEntry>>::failure(ErrorCode::ReadError,
                                                       "Failed reading archive header");
    }
    if (std::memcmp(hdr, kNzarMagic, 4) != 0) {
        return Result<std::vector<NzarEntry>>::failure(ErrorCode::BadMagic,
                                                       "Not a NanoZip (.nzar) archive");
    }
    const uint8_t version = hdr[4];
    const uint8_t reserved = hdr[5];
    const uint32_t entry_count = get_u32_le(hdr + 6);

    if (version > Archive::kFormatVersion) {
        return Result<std::vector<NzarEntry>>::failure(
            ErrorCode::UnsupportedVersion,
            "Unsupported .nzar version " + std::to_string(version));
    }
    if (version == 0 || reserved != 0) {
        return Result<std::vector<NzarEntry>>::failure(ErrorCode::HeaderCorrupt,
                                                       "Invalid .nzar header fields");
    }

    uint8_t ftr[Archive::kFooterBytes]{};
    in.seekg(static_cast<std::streamoff>(file_size - Archive::kFooterBytes), std::ios::beg);
    if (!in.read(reinterpret_cast<char*>(ftr), Archive::kFooterBytes)) {
        return Result<std::vector<NzarEntry>>::failure(ErrorCode::Truncated,
                                                       "Failed reading archive footer");
    }
    if (std::memcmp(ftr + 12, kNzaeFooter, 4) != 0) {
        return Result<std::vector<NzarEntry>>::failure(ErrorCode::Truncated,
                                                       "Missing or invalid NZAE archive footer");
    }

    const uint64_t index_offset = get_u64_le(ftr);
    const uint32_t expected_crc = get_u32_le(ftr + 8);
    const uint64_t footer_offset = file_size - Archive::kFooterBytes;

    if (index_offset < Archive::kHeaderBytes || index_offset > footer_offset) {
        return Result<std::vector<NzarEntry>>::failure(ErrorCode::HeaderCorrupt,
                                                       "Invalid archive index offset");
    }
    const uint64_t index_bytes_len = footer_offset - index_offset;
    if (index_bytes_len > Archive::kMaxIndexBytes) {
        return Result<std::vector<NzarEntry>>::failure(ErrorCode::SizeLimit,
                                                       "Archive index exceeds safety limit");
    }

    std::vector<uint8_t> idx_buf(static_cast<std::size_t>(index_bytes_len));
    in.seekg(static_cast<std::streamoff>(index_offset), std::ios::beg);
    if (index_bytes_len > 0 &&
        !in.read(reinterpret_cast<char*>(idx_buf.data()),
                 static_cast<std::streamsize>(index_bytes_len))) {
        return Result<std::vector<NzarEntry>>::failure(ErrorCode::Truncated,
                                                       "Failed reading archive index");
    }

    if (Crc32::compute(idx_buf) != expected_crc) {
        return Result<std::vector<NzarEntry>>::failure(ErrorCode::HeaderCorrupt,
                                                       "Archive index CRC-32 mismatch");
    }

    std::vector<NzarEntry> entries;
    if (static_cast<uint64_t>(entry_count) * 35ULL > index_bytes_len) {
        return Result<std::vector<NzarEntry>>::failure(ErrorCode::HeaderCorrupt,
                                                       "Entry count inconsistent with index size");
    }
    entries.reserve(entry_count);

    std::size_t pos = 0;
    for (uint32_t i = 0; i < entry_count; ++i) {
        if (pos + 2 > idx_buf.size()) {
            return Result<std::vector<NzarEntry>>::failure(ErrorCode::HeaderCorrupt,
                                                           "Truncated entry in archive index");
        }
        const uint16_t path_len = get_u16_le(idx_buf.data() + pos);
        pos += 2;
        if (pos + path_len + 1 + 8 + 8 + 8 + 8 > idx_buf.size()) {
            return Result<std::vector<NzarEntry>>::failure(ErrorCode::HeaderCorrupt,
                                                           "Truncated entry fields in index");
        }
        NzarEntry e;
        e.path.assign(reinterpret_cast<const char*>(idx_buf.data() + pos), path_len);
        pos += path_len;
        const uint8_t kind_byte = idx_buf[pos++];
        if (kind_byte > 1) {
            return Result<std::vector<NzarEntry>>::failure(ErrorCode::HeaderCorrupt,
                                                           "Unknown archive entry kind");
        }
        e.kind = static_cast<EntryKind>(kind_byte);
        e.mtime = get_u64_le(idx_buf.data() + pos);
        pos += 8;
        e.size = get_u64_le(idx_buf.data() + pos);
        pos += 8;
        e.offset = get_u64_le(idx_buf.data() + pos);
        pos += 8;
        e.comp_size = get_u64_le(idx_buf.data() + pos);
        pos += 8;

        if (!Archive::is_safe_relative_path(e.path)) {
            return Result<std::vector<NzarEntry>>::failure(
                ErrorCode::HeaderCorrupt,
                "Unsafe path in archive rejected: " + e.path,
                "Archives cannot contain absolute paths, drive letters, or '..' segments.");
        }
        if (e.kind == EntryKind::File &&
            (e.offset < Archive::kHeaderBytes || e.offset > index_offset ||
             e.comp_size > index_offset - e.offset)) {
            return Result<std::vector<NzarEntry>>::failure(
                ErrorCode::HeaderCorrupt, "Archive entry stream bounds exceed file");
        }

        entries.push_back(std::move(e));
    }

    if (pos != idx_buf.size()) {
        return Result<std::vector<NzarEntry>>::failure(ErrorCode::HeaderCorrupt,
                                                       "Trailing bytes in archive index");
    }

    return Result<std::vector<NzarEntry>>::success(std::move(entries));
}

bool ensure_no_symlink_in_path(const fs::path& root, const fs::path& target_rel) {
    std::error_code ec;
    fs::path cur = root;
    for (const auto& part : target_rel) {
        cur /= part;
        const fs::file_status st = fs::symlink_status(cur, ec);
        if (!ec && fs::is_symlink(st)) {
            return false;
        }
    }
    return true;
}

fs::path resolve_collision_path(const fs::path& target, CollisionPolicy policy, bool& should_skip) {
    should_skip = false;
    std::error_code ec;
    if (!fs::exists(target, ec)) {
        return target;
    }
    if (policy == CollisionPolicy::Overwrite) {
        return target;
    }
    if (policy == CollisionPolicy::Skip) {
        should_skip = true;
        return target;
    }

    const fs::path parent = target.parent_path();
    const std::string stem = target.stem().string();
    const std::string ext = target.extension().string();
    for (int n = 1; n < 100000; ++n) {
        const fs::path cand = parent / (stem + " (" + std::to_string(n) + ")" + ext);
        if (!fs::exists(cand, ec)) {
            return cand;
        }
    }
    should_skip = true;
    return target;
}

std::string unique_archive_path(const std::string& candidate,
                                std::unordered_set<std::string>& used) {
    if (used.insert(candidate).second) {
        return candidate;
    }
    const fs::path p(candidate);
    const fs::path parent = p.parent_path();
    const std::string stem = p.stem().string();
    const std::string ext = p.extension().string();
    for (int n = 1; n < 100000; ++n) {
        const fs::path alt = parent / (stem + " (" + std::to_string(n) + ")" + ext);
        const std::string alt_str = alt.generic_string();
        if (used.insert(alt_str).second) {
            return alt_str;
        }
    }
    return candidate;
}

}  // namespace

bool Archive::is_safe_relative_path(const std::string& path) noexcept {
    if (path.empty() || path.size() > 4096) {
        return false;
    }
    if (path[0] == '/' || path[0] == '\\') {
        return false;
    }
    // Reject Windows drive letters like C:...
    if (path.size() >= 2 && std::isalpha(static_cast<unsigned char>(path[0])) && path[1] == ':') {
        return false;
    }
    for (unsigned char c : path) {
        if (c == '\0' || c == '\\') {
            return false;
        }
    }

    // Check every '/' separated segment
    std::size_t start = 0;
    while (start <= path.size()) {
        const std::size_t slash = path.find('/', start);
        const std::size_t end = (slash == std::string::npos) ? path.size() : slash;
        const std::string_view seg(path.data() + start, end - start);
        if (seg.empty() || seg == "." || seg == "..") {
            return false;
        }
        if (slash == std::string::npos) {
            break;
        }
        start = slash + 1;
    }
    return true;
}

std::string Archive::normalize_relative_path(const std::string& raw) {
    std::string norm;
    norm.reserve(raw.size());
    for (char c : raw) {
        norm.push_back(c == '\\' ? '/' : c);
    }

    std::vector<std::string> parts;
    std::size_t start = 0;
    while (start < norm.size()) {
        const std::size_t slash = norm.find('/', start);
        const std::size_t end = (slash == std::string::npos) ? norm.size() : slash;
        const std::string seg = norm.substr(start, end - start);
        if (!seg.empty() && seg != ".") {
            if (seg == "..") {
                if (!parts.empty()) {
                    parts.pop_back();
                }
            } else {
                parts.push_back(seg);
            }
        }
        if (slash == std::string::npos) {
            break;
        }
        start = slash + 1;
    }

    std::string out;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) {
            out.push_back('/');
        }
        out += parts[i];
    }
    return out;
}

Result<ArchiveStats> Archive::create_from_directory(const std::string& dir_path,
                                                    const std::string& output_nzar,
                                                    const CompressOptions& options) {
    std::error_code ec;
    if (!fs::exists(dir_path, ec)) {
        return Result<ArchiveStats>::failure(ErrorCode::FileNotFound,
                                            "Directory does not exist: " + dir_path);
    }
    if (!fs::is_directory(dir_path, ec)) {
        return Result<ArchiveStats>::failure(ErrorCode::UnsupportedType,
                                            "Path is not a directory: " + dir_path);
    }

    const fs::path root(dir_path);
    std::vector<ArchiveInput> inputs;

    for (fs::recursive_directory_iterator it(
             root, fs::directory_options::skip_permission_denied, ec),
         end;
         it != end && !ec; it.increment(ec)) {
        if (it->is_symlink(ec)) {
            continue;  // Never follow symlinks when archiving
        }
        const fs::path rel = fs::relative(it->path(), root, ec);
        if (ec) {
            continue;
        }
        const std::string norm = normalize_relative_path(rel.generic_string());
        if (!is_safe_relative_path(norm)) {
            continue;
        }
        if (it->is_directory(ec) || it->is_regular_file(ec)) {
            inputs.push_back(ArchiveInput{it->path().string(), norm});
        }
    }

    std::sort(inputs.begin(), inputs.end(), [](const ArchiveInput& a, const ArchiveInput& b) {
        return a.archive_path < b.archive_path;
    });

    return create_from_inputs(inputs, output_nzar, options);
}

Result<ArchiveStats> Archive::create_from_inputs(const std::vector<ArchiveInput>& inputs,
                                                 const std::string& output_nzar,
                                                 const CompressOptions& options) {
    const auto t0 = std::chrono::steady_clock::now();
    std::error_code ec;

    const fs::path out_fs(output_nzar);
    const fs::path tmp_fs = out_fs.string() + ".nanozip.tmp";
    auto cleanup = [&tmp_fs]() {
        std::error_code rm_ec;
        fs::remove(tmp_fs, rm_ec);
    };

    std::ofstream out(tmp_fs, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        return Result<ArchiveStats>::failure(ErrorCode::WriteError,
                                            "Cannot create archive file: " + output_nzar);
    }

    // Write placeholder 10-byte global header
    std::vector<uint8_t> hdr_buf;
    hdr_buf.insert(hdr_buf.end(), kNzarMagic, kNzarMagic + 4);
    hdr_buf.push_back(kFormatVersion);
    hdr_buf.push_back(0);
    put_u32_le(hdr_buf, 0);
    out.write(reinterpret_cast<const char*>(hdr_buf.data()),
              static_cast<std::streamsize>(hdr_buf.size()));

    std::vector<NzarEntry> entries;
    entries.reserve(inputs.size());
    std::unordered_set<std::string> used_paths;

    uint32_t file_count = 0;
    uint32_t dir_count = 0;
    uint64_t total_orig = 0;

    const fs::path stage_nzip = tmp_fs.string() + ".entry.nzip";

    for (const auto& inp : inputs) {
        if (!fs::exists(inp.source_path, ec)) {
            cleanup();
            return Result<ArchiveStats>::failure(ErrorCode::FileNotFound,
                                                "Input path does not exist: " + inp.source_path);
        }
        if (fs::is_symlink(fs::symlink_status(inp.source_path, ec))) {
            continue;
        }

        std::string rel = inp.archive_path.empty()
                              ? fs::path(inp.source_path).filename().generic_string()
                              : inp.archive_path;
        rel = normalize_relative_path(rel);
        if (!is_safe_relative_path(rel)) {
            cleanup();
            return Result<ArchiveStats>::failure(ErrorCode::UnsupportedType,
                                                "Invalid archive entry path: " + rel);
        }
        rel = unique_archive_path(rel, used_paths);

        NzarEntry entry;
        entry.path = rel;
        entry.mtime = get_mtime_seconds(inp.source_path);

        if (fs::is_directory(inp.source_path, ec)) {
            entry.kind = EntryKind::Directory;
            entry.size = 0;
            entry.comp_size = 0;

            std::vector<uint8_t> eh;
            put_u16_le(eh, static_cast<uint16_t>(entry.path.size()));
            eh.insert(eh.end(), entry.path.begin(), entry.path.end());
            eh.push_back(static_cast<uint8_t>(entry.kind));
            put_u64_le(eh, entry.mtime);
            put_u64_le(eh, 0);
            put_u64_le(eh, 0);

            out.write(reinterpret_cast<const char*>(eh.data()),
                      static_cast<std::streamsize>(eh.size()));
            entry.offset = static_cast<uint64_t>(out.tellp());
            ++dir_count;
            entries.push_back(std::move(entry));
            continue;
        }

        entry.kind = EntryKind::File;
        CompressOptions file_opts = options;
        file_opts.include_metadata = true;
        file_opts.filename = fs::path(rel).filename().string();
        file_opts.mtime = static_cast<int64_t>(entry.mtime);

        const uint64_t raw_fsize = fs::file_size(inp.source_path, ec);
        if (!ec && raw_fsize <= 4ULL * 1024ULL * 1024ULL) {
            std::ifstream raw_in(inp.source_path, std::ios::binary);
            if (!raw_in.is_open()) {
                cleanup();
                return Result<ArchiveStats>::failure(ErrorCode::ReadError,
                                                    "Cannot read input file: " + inp.source_path);
            }
            std::vector<uint8_t> raw_buf(static_cast<std::size_t>(raw_fsize));
            if (raw_fsize > 0 &&
                !raw_in.read(reinterpret_cast<char*>(raw_buf.data()),
                             static_cast<std::streamsize>(raw_fsize))) {
                cleanup();
                return Result<ArchiveStats>::failure(ErrorCode::ReadError,
                                                    "Failed reading input file: " + inp.source_path);
            }
            const auto c_bytes = Container::compress_bytes(raw_buf, file_opts);
            if (!c_bytes.ok()) {
                cleanup();
                return Result<ArchiveStats>::failure(c_bytes.error());
            }
            const auto& nzip_vec = c_bytes.value();
            entry.size = raw_fsize;
            entry.comp_size = nzip_vec.size();
            total_orig += entry.size;
            ++file_count;

            std::vector<uint8_t> eh;
            put_u16_le(eh, static_cast<uint16_t>(entry.path.size()));
            eh.insert(eh.end(), entry.path.begin(), entry.path.end());
            eh.push_back(static_cast<uint8_t>(entry.kind));
            put_u64_le(eh, entry.mtime);
            put_u64_le(eh, entry.size);
            put_u64_le(eh, entry.comp_size);

            out.write(reinterpret_cast<const char*>(eh.data()),
                      static_cast<std::streamsize>(eh.size()));
            entry.offset = static_cast<uint64_t>(out.tellp());
            if (!nzip_vec.empty()) {
                out.write(reinterpret_cast<const char*>(nzip_vec.data()),
                          static_cast<std::streamsize>(nzip_vec.size()));
            }
        } else {
            const auto c_res =
                Container::compress_file(inp.source_path, stage_nzip.string(), file_opts);
            if (!c_res.ok()) {
                fs::remove(stage_nzip, ec);
                cleanup();
                return Result<ArchiveStats>::failure(c_res.error());
            }

            entry.size = c_res.value().original_size;
            entry.comp_size = c_res.value().compressed_size;
            total_orig += entry.size;
            ++file_count;

            std::vector<uint8_t> eh;
            put_u16_le(eh, static_cast<uint16_t>(entry.path.size()));
            eh.insert(eh.end(), entry.path.begin(), entry.path.end());
            eh.push_back(static_cast<uint8_t>(entry.kind));
            put_u64_le(eh, entry.mtime);
            put_u64_le(eh, entry.size);
            put_u64_le(eh, entry.comp_size);

            out.write(reinterpret_cast<const char*>(eh.data()),
                      static_cast<std::streamsize>(eh.size()));
            entry.offset = static_cast<uint64_t>(out.tellp());

            std::ifstream nzip_in(stage_nzip, std::ios::binary);
            std::array<char, 65536> copy_buf{};
            while (nzip_in.good()) {
                nzip_in.read(copy_buf.data(), static_cast<std::streamsize>(copy_buf.size()));
                const std::streamsize got = nzip_in.gcount();
                if (got > 0) {
                    out.write(copy_buf.data(), got);
                }
            }
            nzip_in.close();
            fs::remove(stage_nzip, ec);
        }

        if (!out.good()) {
            cleanup();
            return Result<ArchiveStats>::failure(ErrorCode::WriteError,
                                                "Failed writing archive entry");
        }
        entries.push_back(std::move(entry));
    }

    // Serialize trailing Index
    const uint64_t index_offset = static_cast<uint64_t>(out.tellp());
    std::vector<uint8_t> idx_buf;
    for (const auto& e : entries) {
        put_u16_le(idx_buf, static_cast<uint16_t>(e.path.size()));
        idx_buf.insert(idx_buf.end(), e.path.begin(), e.path.end());
        idx_buf.push_back(static_cast<uint8_t>(e.kind));
        put_u64_le(idx_buf, e.mtime);
        put_u64_le(idx_buf, e.size);
        put_u64_le(idx_buf, e.offset);
        put_u64_le(idx_buf, e.comp_size);
    }
    if (!idx_buf.empty()) {
        out.write(reinterpret_cast<const char*>(idx_buf.data()),
                  static_cast<std::streamsize>(idx_buf.size()));
    }

    const uint32_t index_crc = Crc32::compute(idx_buf);
    std::vector<uint8_t> ftr;
    put_u64_le(ftr, index_offset);
    put_u32_le(ftr, index_crc);
    ftr.insert(ftr.end(), kNzaeFooter, kNzaeFooter + 4);
    out.write(reinterpret_cast<const char*>(ftr.data()), static_cast<std::streamsize>(ftr.size()));

    // Patch entry_count in global header
    std::vector<uint8_t> count_buf;
    put_u32_le(count_buf, static_cast<uint32_t>(entries.size()));
    out.seekp(6, std::ios::beg);
    out.write(reinterpret_cast<const char*>(count_buf.data()), 4);
    out.flush();
    if (!out.good()) {
        out.close();
        cleanup();
        return Result<ArchiveStats>::failure(ErrorCode::WriteError,
                                            "Failed finalizing archive file");
    }
    out.close();

    fs::rename(tmp_fs, out_fs, ec);
    if (ec) {
        cleanup();
        return Result<ArchiveStats>::failure(ErrorCode::WriteError,
                                            "Failed renaming archive into place");
    }

    const auto t1 = std::chrono::steady_clock::now();
    ArchiveStats stats;
    stats.entry_count = static_cast<uint32_t>(entries.size());
    stats.file_count = file_count;
    stats.dir_count = dir_count;
    stats.total_original_size = total_orig;
    stats.archive_size = fs::file_size(out_fs, ec);
    stats.duration_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return Result<ArchiveStats>::success(stats);
}

Result<std::vector<NzarEntry>> Archive::list(const std::string& nzar_path) {
    std::error_code ec;
    if (!fs::exists(nzar_path, ec)) {
        return Result<std::vector<NzarEntry>>::failure(ErrorCode::FileNotFound,
                                                       "Archive not found: " + nzar_path);
    }
    std::ifstream in(nzar_path, std::ios::binary | std::ios::ate);
    if (!in.is_open()) {
        return Result<std::vector<NzarEntry>>::failure(ErrorCode::ReadError,
                                                       "Cannot open archive: " + nzar_path);
    }
    const auto sz_off = in.tellg();
    if (sz_off < 0) {
        return Result<std::vector<NzarEntry>>::failure(ErrorCode::ReadError,
                                                       "Cannot determine archive size");
    }
    return read_archive_index(in, static_cast<uint64_t>(sz_off));
}

Result<ArchiveStats> Archive::extract(const std::string& nzar_path, const std::string& dest_dir,
                                      const ArchiveExtractOptions& options) {
    const auto t0 = std::chrono::steady_clock::now();
    std::error_code ec;
    if (!fs::exists(nzar_path, ec)) {
        return Result<ArchiveStats>::failure(ErrorCode::FileNotFound,
                                            "Archive not found: " + nzar_path);
    }

    std::ifstream in(nzar_path, std::ios::binary | std::ios::ate);
    if (!in.is_open()) {
        return Result<ArchiveStats>::failure(ErrorCode::ReadError,
                                            "Cannot open archive: " + nzar_path);
    }
    const auto sz_off = in.tellg();
    if (sz_off < 0) {
        return Result<ArchiveStats>::failure(ErrorCode::ReadError,
                                            "Cannot determine archive size");
    }
    const uint64_t archive_size = static_cast<uint64_t>(sz_off);

    auto idx_res = read_archive_index(in, archive_size);
    if (!idx_res.ok()) {
        return Result<ArchiveStats>::failure(idx_res.error());
    }
    const auto& entries = idx_res.value();

    fs::create_directories(dest_dir, ec);
    if (ec) {
        return Result<ArchiveStats>::failure(ErrorCode::WriteError,
                                            "Cannot create destination directory: " + dest_dir);
    }
    const fs::path dest_root = fs::weakly_canonical(dest_dir, ec);
    if (ec) {
        return Result<ArchiveStats>::failure(ErrorCode::WriteError,
                                            "Invalid destination directory: " + dest_dir);
    }

    std::unordered_set<std::string> filter(options.only_paths.begin(), options.only_paths.end());

    ArchiveStats stats;
    stats.archive_size = archive_size;

    const fs::path tmp_nzip = dest_root / ".nanozip_extract_tmp.nzip";
    auto cleanup_stage = [&tmp_nzip]() {
        std::error_code rm_ec;
        fs::remove(tmp_nzip, rm_ec);
    };

    for (const auto& e : entries) {
        if (!filter.empty() && filter.find(e.path) == filter.end()) {
            continue;
        }
        if (!is_safe_relative_path(e.path)) {
            cleanup_stage();
            return Result<ArchiveStats>::failure(ErrorCode::HeaderCorrupt,
                                                "Unsafe entry path rejected: " + e.path);
        }

        const fs::path rel_fs(e.path);
        const fs::path raw_target = dest_root / rel_fs;
        if (!ensure_no_symlink_in_path(dest_root, rel_fs)) {
            cleanup_stage();
            return Result<ArchiveStats>::failure(ErrorCode::HeaderCorrupt,
                                                "Symlink escape blocked for entry: " + e.path);
        }

        if (e.kind == EntryKind::Directory) {
            fs::create_directories(raw_target, ec);
            if (ec) {
                cleanup_stage();
                return Result<ArchiveStats>::failure(ErrorCode::WriteError,
                                                    "Failed creating directory: " +
                                                        raw_target.string());
            }
            set_mtime_seconds(raw_target, e.mtime);
            ++stats.dir_count;
            ++stats.entry_count;
            continue;
        }

        // Ensure parent directory exists without symlink escapes
        if (rel_fs.has_parent_path()) {
            if (!ensure_no_symlink_in_path(dest_root, rel_fs.parent_path())) {
                cleanup_stage();
                return Result<ArchiveStats>::failure(
                    ErrorCode::HeaderCorrupt,
                    "Symlink escape blocked in parent path: " + e.path);
            }
            fs::create_directories(raw_target.parent_path(), ec);
        }

        bool skip = false;
        const fs::path final_target =
            resolve_collision_path(raw_target, options.on_conflict, skip);
        if (skip) {
            continue;
        }

        // Fast in-memory extraction for entries <= 4 MiB; stream larger entries via stage file.
        if (e.comp_size <= 4ULL * 1024ULL * 1024ULL) {
            std::vector<uint8_t> nzip_slice(static_cast<std::size_t>(e.comp_size));
            in.seekg(static_cast<std::streamoff>(e.offset), std::ios::beg);
            if (e.comp_size > 0 &&
                !in.read(reinterpret_cast<char*>(nzip_slice.data()),
                         static_cast<std::streamsize>(e.comp_size))) {
                return Result<ArchiveStats>::failure(ErrorCode::Truncated,
                                                    "Archive truncated inside entry: " + e.path);
            }
            const auto dec_res =
                Container::decompress_bytes(nzip_slice, options.decompress_options);
            if (!dec_res.ok()) {
                return Result<ArchiveStats>::failure(dec_res.error().code,
                                                    "Entry '" + e.path + "': " +
                                                        dec_res.error().message,
                                                    dec_res.error().hint);
            }
            const auto& decoded = dec_res.value();
            std::ofstream fout(final_target, std::ios::binary | std::ios::trunc);
            if (!fout.is_open()) {
                return Result<ArchiveStats>::failure(ErrorCode::WriteError,
                                                    "Cannot write extracted file: " +
                                                        final_target.string());
            }
            if (!decoded.empty()) {
                fout.write(reinterpret_cast<const char*>(decoded.data()),
                           static_cast<std::streamsize>(decoded.size()));
            }
            if (!fout.good()) {
                return Result<ArchiveStats>::failure(ErrorCode::WriteError,
                                                    "Failed writing extracted file: " +
                                                        final_target.string());
            }
            set_mtime_seconds(final_target, e.mtime);
            stats.total_original_size += decoded.size();
            ++stats.file_count;
            ++stats.entry_count;
            continue;
        }

        // Copy embedded .nzip slice to stage file and decompress via Container
        in.seekg(static_cast<std::streamoff>(e.offset), std::ios::beg);
        {
            std::ofstream st_out(tmp_nzip, std::ios::binary | std::ios::trunc);
            if (!st_out.is_open()) {
                cleanup_stage();
                return Result<ArchiveStats>::failure(ErrorCode::WriteError,
                                                    "Cannot create extraction staging file");
            }
            uint64_t remaining = e.comp_size;
            std::array<char, 65536> buf{};
            while (remaining > 0) {
                const std::size_t chunk =
                    static_cast<std::size_t>(std::min<uint64_t>(remaining, buf.size()));
                if (!in.read(buf.data(), static_cast<std::streamsize>(chunk))) {
                    st_out.close();
                    cleanup_stage();
                    return Result<ArchiveStats>::failure(ErrorCode::Truncated,
                                                        "Archive truncated inside entry: " +
                                                            e.path);
                }
                st_out.write(buf.data(), static_cast<std::streamsize>(chunk));
                remaining -= chunk;
            }
        }

        const auto dec_res = Container::decompress_file(tmp_nzip.string(), final_target.string(),
                                                        options.decompress_options);
        cleanup_stage();
        if (!dec_res.ok()) {
            return Result<ArchiveStats>::failure(dec_res.error().code,
                                                "Entry '" + e.path + "': " +
                                                    dec_res.error().message,
                                                dec_res.error().hint);
        }

        set_mtime_seconds(final_target, e.mtime);
        stats.total_original_size += dec_res.value().original_size;
        ++stats.file_count;
        ++stats.entry_count;
    }

    const auto t1 = std::chrono::steady_clock::now();
    stats.duration_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return Result<ArchiveStats>::success(stats);
}

Result<std::vector<uint8_t>> Archive::extract_entry_bytes(const std::string& nzar_path,
                                                          const std::string& entry_path,
                                                          const DecompressOptions& options) {
    std::error_code ec;
    if (!fs::exists(nzar_path, ec)) {
        return Result<std::vector<uint8_t>>::failure(ErrorCode::FileNotFound,
                                                     "Archive not found: " + nzar_path);
    }

    std::ifstream in(nzar_path, std::ios::binary | std::ios::ate);
    if (!in.is_open()) {
        return Result<std::vector<uint8_t>>::failure(ErrorCode::ReadError,
                                                     "Cannot open archive: " + nzar_path);
    }
    const auto sz_off = in.tellg();
    if (sz_off < 0) {
        return Result<std::vector<uint8_t>>::failure(ErrorCode::ReadError,
                                                     "Cannot determine archive size");
    }

    auto idx_res = read_archive_index(in, static_cast<uint64_t>(sz_off));
    if (!idx_res.ok()) {
        return Result<std::vector<uint8_t>>::failure(idx_res.error());
    }

    for (const auto& e : idx_res.value()) {
        if (e.path == entry_path) {
            if (e.kind != EntryKind::File) {
                return Result<std::vector<uint8_t>>::failure(ErrorCode::UnsupportedType,
                                                             "Entry is a directory, not a file");
            }
            if (e.comp_size > options.max_output_bytes) {
                return Result<std::vector<uint8_t>>::failure(ErrorCode::SizeLimit,
                                                             "Entry exceeds size limit");
            }
            std::vector<uint8_t> nzip_slice(static_cast<std::size_t>(e.comp_size));
            in.seekg(static_cast<std::streamoff>(e.offset), std::ios::beg);
            if (e.comp_size > 0 &&
                !in.read(reinterpret_cast<char*>(nzip_slice.data()),
                         static_cast<std::streamsize>(e.comp_size))) {
                return Result<std::vector<uint8_t>>::failure(ErrorCode::Truncated,
                                                             "Truncated entry stream");
            }
            return Container::decompress_bytes(nzip_slice, options);
        }
    }

    return Result<std::vector<uint8_t>>::failure(ErrorCode::FileNotFound,
                                                 "Entry not found in archive: " + entry_path);
}

}  // namespace nanozip
