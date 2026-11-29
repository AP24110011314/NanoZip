#pragma once

#include "nanozip/container.hpp"
#include "nanozip/errors.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace nanozip {

enum class EntryKind : uint8_t {
    File = 0,
    Directory = 1
};

enum class CollisionPolicy {
    Overwrite,
    Skip,
    Rename
};

struct NzarEntry {
    std::string path;  // normalized relative UTF-8 path ('/' separated)
    EntryKind kind = EntryKind::File;
    uint64_t mtime = 0;
    uint64_t size = 0;
    uint64_t offset = 0;     // byte offset in .nzar of the .nzip stream
    uint64_t comp_size = 0;  // size of .nzip stream (0 for directories)
};

struct ArchiveStats {
    uint32_t entry_count = 0;
    uint32_t file_count = 0;
    uint32_t dir_count = 0;
    uint64_t total_original_size = 0;
    uint64_t archive_size = 0;
    double duration_ms = 0.0;
};

struct ArchiveInput {
    std::string source_path;   // on disk path
    std::string archive_path;  // optional explicit normalized relative path
};

struct ArchiveExtractOptions {
    CollisionPolicy on_conflict = CollisionPolicy::Overwrite;
    std::vector<std::string> only_paths;  // empty = extract all
    DecompressOptions decompress_options{};
};

class Archive {
public:
    static constexpr uint8_t kFormatVersion = 1;
    static constexpr std::size_t kHeaderBytes = 10;
    static constexpr std::size_t kFooterBytes = 16;
    static constexpr std::size_t kMaxIndexBytes = 128U * 1024U * 1024U;

    [[nodiscard]] static Result<ArchiveStats> create_from_directory(
        const std::string& dir_path, const std::string& output_nzar,
        const CompressOptions& options = {});

    [[nodiscard]] static Result<ArchiveStats> create_from_inputs(
        const std::vector<ArchiveInput>& inputs, const std::string& output_nzar,
        const CompressOptions& options = {});

    [[nodiscard]] static Result<std::vector<NzarEntry>> list(const std::string& nzar_path);

    [[nodiscard]] static Result<ArchiveStats> extract(
        const std::string& nzar_path, const std::string& dest_dir,
        const ArchiveExtractOptions& options = {});

    [[nodiscard]] static Result<std::vector<uint8_t>> extract_entry_bytes(
        const std::string& nzar_path, const std::string& entry_path,
        const DecompressOptions& options = {});

    [[nodiscard]] static bool is_safe_relative_path(const std::string& path) noexcept;
    [[nodiscard]] static std::string normalize_relative_path(const std::string& raw);
};

}  // namespace nanozip
