#include "remote_archive/archive_catalog.hpp"

#include <archive.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <system_error>

namespace remote_archive::catalog {
namespace {

struct ArchiveReadDeleter {
    void operator()(archive* value) const noexcept {
        archive_read_free(value);
    }
};

using ArchiveReadPtr = std::unique_ptr<archive, ArchiveReadDeleter>;

std::string lowercase(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    return value;
}

bool has_suffix(const std::string& value, std::string_view suffix) {
    return value.size() >= suffix.size() &&
           value.compare(
               value.size() - suffix.size(),
               suffix.size(),
               suffix.data(),
               suffix.size()) == 0;
}

bool is_gzip_tar(const std::filesystem::path& path) {
    ArchiveReadPtr reader(archive_read_new());
    if (!reader) {
        throw std::runtime_error("Could not allocate archive signature reader");
    }

    if (archive_read_support_filter_all(reader.get()) < ARCHIVE_WARN ||
        archive_read_support_format_tar(reader.get()) < ARCHIVE_WARN ||
        archive_read_support_format_raw(reader.get()) < ARCHIVE_WARN) {
        throw std::runtime_error("Could not configure archive signature reader");
    }

    const auto filename = path.string();
    if (archive_read_open_filename(reader.get(), filename.c_str(), 64 * 1024) < ARCHIVE_WARN) {
        return false;
    }

    archive_entry* entry = nullptr;
    archive_read_next_header(reader.get(), &entry);
    return (archive_format(reader.get()) & ARCHIVE_FORMAT_BASE_MASK) ==
               ARCHIVE_FORMAT_TAR &&
           archive_filter_code(reader.get(), 0) == ARCHIVE_FILTER_GZIP;
}

std::string detect_archive_format(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        throw std::runtime_error("Could not read archive signature");
    }

    std::array<std::uint8_t, 512> signature{};
    input.read(
        reinterpret_cast<char*>(signature.data()),
        static_cast<std::streamsize>(signature.size()));
    if (input.bad()) {
        throw std::runtime_error("Error while reading archive signature");
    }
    const auto bytes_read = static_cast<std::size_t>(input.gcount());

    if (bytes_read >= 4 &&
        signature[0] == 'P' && signature[1] == 'K' &&
        ((signature[2] == 0x03 && signature[3] == 0x04) ||
         (signature[2] == 0x05 && signature[3] == 0x06) ||
         (signature[2] == 0x07 && signature[3] == 0x08))) {
        return "zip";
    }
    if (bytes_read >= 6 &&
        signature[0] == 0x37 && signature[1] == 0x7a &&
        signature[2] == 0xbc && signature[3] == 0xaf &&
        signature[4] == 0x27 && signature[5] == 0x1c) {
        return "7z";
    }
    if (bytes_read >= 7 &&
        signature[0] == 'R' && signature[1] == 'a' &&
        signature[2] == 'r' && signature[3] == '!' &&
        signature[4] == 0x1a && signature[5] == 0x07 &&
        (signature[6] == 0x00 ||
         (bytes_read >= 8 && signature[6] == 0x01 && signature[7] == 0x00))) {
        return "rar";
    }
    if (bytes_read >= 263 &&
        signature[257] == 'u' && signature[258] == 's' &&
        signature[259] == 't' && signature[260] == 'a' &&
        signature[261] == 'r' &&
        (signature[262] == 0x00 || signature[262] == ' ')) {
        return "tar";
    }
    if (bytes_read >= 3 &&
        signature[0] == 0x1f && signature[1] == 0x8b &&
        signature[2] == 0x08) {
        return is_gzip_tar(path) ? "tar.gz" : "gzip";
    }
    return {};
}

std::string format_from_extension(const std::filesystem::path& path) {
    const auto filename = lowercase(path.filename().string());
    if (has_suffix(filename, ".tar.gz") || has_suffix(filename, ".tgz")) {
        return "tar.gz";
    }
    if (has_suffix(filename, ".zip")) {
        return "zip";
    }
    if (has_suffix(filename, ".7z")) {
        return "7z";
    }
    if (has_suffix(filename, ".rar")) {
        return "rar";
    }
    if (has_suffix(filename, ".tar")) {
        return "tar";
    }
    if (has_suffix(filename, ".gz") || has_suffix(filename, ".gzip")) {
        return "gzip";
    }
    return {};
}

std::string extension_for_format(const std::string& format_id) {
    if (format_id == "zip") {
        return ".zip";
    }
    if (format_id == "7z") {
        return ".7z";
    }
    if (format_id == "gzip") {
        return ".gz";
    }
    if (format_id == "rar") {
        return ".rar";
    }
    if (format_id == "tar") {
        return ".tar";
    }
    if (format_id == "tar.gz") {
        return ".tar.gz";
    }
    throw std::invalid_argument("Unsupported detected archive format");
}

std::string stem_for_correction(
    const std::filesystem::path& source,
    const std::string& current_format) {
    const auto filename = source.filename().string();
    const auto lowercase_filename = lowercase(filename);
    std::string_view suffix;

    if (current_format == "tar.gz") {
        suffix = has_suffix(lowercase_filename, ".tar.gz") ? ".tar.gz" : ".tgz";
    } else if (current_format == "gzip") {
        suffix = has_suffix(lowercase_filename, ".gzip") ? ".gzip" : ".gz";
    } else if (current_format == "zip") {
        suffix = ".zip";
    } else if (current_format == "7z") {
        suffix = ".7z";
    } else if (current_format == "rar") {
        suffix = ".rar";
    } else if (current_format == "tar") {
        suffix = ".tar";
    }

    return suffix.empty()
               ? source.stem().string()
               : filename.substr(0, filename.size() - suffix.size());
}

bool path_exists(const std::filesystem::path& path) {
    std::error_code error;
    const auto status = std::filesystem::symlink_status(path, error);
    if (error == std::errc::no_such_file_or_directory) {
        return false;
    }
    if (error) {
        throw std::filesystem::filesystem_error(
            "Could not check corrected archive path", path, error);
    }
    return status.type() != std::filesystem::file_type::not_found;
}

std::filesystem::path move_to_unique_name(
    const std::filesystem::path& source,
    const std::string& format_id,
    const std::string& current_format) {
    const auto extension = extension_for_format(format_id);
    const auto stem = stem_for_correction(source, current_format);
    const auto parent = source.parent_path();

    for (std::uint64_t suffix = 0; suffix < std::numeric_limits<std::uint64_t>::max(); ++suffix) {
        const auto filename = stem +
                              (suffix == 0 ? "" : "_" + std::to_string(suffix)) +
                              extension;
        const auto target = parent / filename;
        if (target == source || path_exists(target)) {
            continue;
        }

        std::error_code error;
        std::filesystem::create_hard_link(source, target, error);
        if (error == std::errc::file_exists) {
            continue;
        }
        if (error) {
            throw std::filesystem::filesystem_error(
                "Could not create corrected archive name", source, target, error);
        }

        const bool removed = std::filesystem::remove(source, error);
        if (error || !removed) {
            std::error_code rollback_error;
            std::filesystem::remove(target, rollback_error);
            if (error) {
                throw std::filesystem::filesystem_error(
                    "Could not remove original archive name", source, error);
            }
            throw std::runtime_error("Could not remove original archive name");
        }
        return target;
    }

    throw std::runtime_error("Could not find a unique corrected archive name");
}

}

std::vector<ArchiveRecord> scan_and_repair_archive_root(
    const std::filesystem::path& root) {
    if (!std::filesystem::is_directory(root)) {
        throw std::invalid_argument("Archive root must be a directory");
    }

    std::vector<std::filesystem::path> files;
    for (std::filesystem::recursive_directory_iterator iterator(root), end;
         iterator != end;
         ++iterator) {
        const auto status = iterator->symlink_status();
        if (std::filesystem::is_symlink(status)) {
            iterator.disable_recursion_pending();
            continue;
        }
        if (std::filesystem::is_regular_file(status)) {
            files.push_back(iterator->path());
        }
    }
    std::sort(files.begin(), files.end());

    std::vector<ArchiveRecord> archives;
    archives.reserve(files.size());
    for (const auto& source : files) {
        std::string format_id;
        try {
            format_id = detect_archive_format(source);
        } catch (const std::exception& error) {
            std::cerr << "Skipping unreadable file " << source << ": "
                      << error.what() << '\n';
            continue;
        }
        if (format_id.empty()) {
            std::cerr << "Skipping unsupported file signature: " << source << '\n';
            continue;
        }

        auto archive_path = source;
        const auto current_format = format_from_extension(source);
        if (current_format != format_id) {
            try {
                archive_path = move_to_unique_name(source, format_id, current_format);
                std::cout << "Corrected archive extension: " << source << " -> "
                          << archive_path << '\n';
            } catch (const std::exception& error) {
                std::cerr << "Could not correct archive extension for " << source
                          << ": " << error.what()
                          << "; listing it with the detected type\n";
            }
        }
        archives.push_back({
            format_id,
            archive_path.lexically_relative(root).generic_string()});
    }

    std::sort(archives.begin(), archives.end(), [](const auto& left, const auto& right) {
        return left.archive_path < right.archive_path;
    });
    return archives;
}

}
