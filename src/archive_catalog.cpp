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

struct ArchiveFormatDescriptor {
    std::string_view id;
    std::string_view canonical_extension;
};

constexpr std::array archive_formats{
    ArchiveFormatDescriptor{"7z", ".7z"},
    ArchiveFormatDescriptor{"gzip", ".gz"},
    ArchiveFormatDescriptor{"rar", ".rar"},
    ArchiveFormatDescriptor{"tar", ".tar"},
    ArchiveFormatDescriptor{"tar.gz", ".tar.gz"},
    ArchiveFormatDescriptor{"zip", ".zip"}};

struct ExtensionAlias {
    std::string_view suffix;
    std::size_t format_index;
};

constexpr std::array extension_aliases{
    ExtensionAlias{".7z", 0},
    ExtensionAlias{".gz", 1},
    ExtensionAlias{".gzip", 1},
    ExtensionAlias{".rar", 2},
    ExtensionAlias{".tar", 3},
    ExtensionAlias{".tar.gz", 4},
    ExtensionAlias{".tgz", 4},
    ExtensionAlias{".zip", 5}};

static_assert([] {
    for (std::size_t index = 1; index < archive_formats.size(); ++index) {
        if (archive_formats[index - 1].id >= archive_formats[index].id) {
            return false;
        }
    }
    for (std::size_t index = 1; index < extension_aliases.size(); ++index) {
        if (extension_aliases[index - 1].suffix >= extension_aliases[index].suffix) {
            return false;
        }
    }
    return true;
}());

std::string lowercase(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    return value;
}

bool has_suffix(std::string_view value, std::string_view suffix) {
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

struct ExtensionMatch {
    const ArchiveFormatDescriptor* format;
    std::string_view suffix;
};

std::string_view extension_suffix(std::string_view filename) {
    if (has_suffix(filename, ".tar.gz")) {
        return ".tar.gz";
    }
    const auto separator = filename.find_last_of('.');
    return separator == std::string_view::npos
               ? std::string_view{}
               : filename.substr(separator);
}

ExtensionMatch format_from_extension(const std::filesystem::path& path) {
    const auto filename = lowercase(path.filename().string());
    const auto suffix = extension_suffix(filename);
    const auto alias = std::lower_bound(
        extension_aliases.begin(),
        extension_aliases.end(),
        suffix,
        [](const ExtensionAlias& entry, std::string_view value) {
            return entry.suffix < value;
        });
    if (alias == extension_aliases.end() || alias->suffix != suffix) {
        return {nullptr, {}};
    }
    return {&archive_formats[alias->format_index], alias->suffix};
}

std::string_view extension_for_format(std::string_view format_id) {
    const auto format = std::lower_bound(
        archive_formats.begin(),
        archive_formats.end(),
        format_id,
        [](const ArchiveFormatDescriptor& entry, std::string_view value) {
            return entry.id < value;
        });
    if (format == archive_formats.end() || format->id != format_id) {
        throw std::invalid_argument("Unsupported detected archive format");
    }
    return format->canonical_extension;
}

std::string stem_for_correction(
    const std::filesystem::path& source,
    std::string_view current_suffix) {
    const auto filename = source.filename().string();
    return current_suffix.empty()
               ? source.stem().string()
               : filename.substr(0, filename.size() - current_suffix.size());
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
    std::string_view format_id,
    std::string_view current_suffix) {
    const auto extension = extension_for_format(format_id);
    const auto stem = stem_for_correction(source, current_suffix);
    const auto parent = source.parent_path();

    for (std::uint64_t suffix = 0; suffix < std::numeric_limits<std::uint64_t>::max(); ++suffix) {
        const auto filename = stem +
                              (suffix == 0 ? "" : "_" + std::to_string(suffix)) +
                              std::string(extension);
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
        const auto current_extension = format_from_extension(source);
        if (current_extension.format == nullptr ||
            current_extension.format->id != format_id) {
            try {
                archive_path = move_to_unique_name(
                    source, format_id, current_extension.suffix);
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
