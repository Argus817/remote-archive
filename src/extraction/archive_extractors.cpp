#include "remote_archive/extraction/archive_extractors.hpp"

#include <archive.h>
#include <archive_entry.h>

#include <array>
#include <cerrno>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

namespace remote_archive::extraction {
namespace {

enum class ArchiveKind {
    zip,
    gzip,
    seven_zip,
    rar,
    tar,
    tar_gzip
};

struct ArchiveReadDeleter {
    void operator()(archive* value) const noexcept {
        archive_read_free(value);
    }
};

struct ArchiveWriteDeleter {
    void operator()(archive* value) const noexcept {
        archive_write_free(value);
    }
};

using ArchiveReadPtr = std::unique_ptr<archive, ArchiveReadDeleter>;
using ArchiveWritePtr = std::unique_ptr<archive, ArchiveWriteDeleter>;

struct StreamContext {
    ArchiveInput* input;
    std::array<char, 64 * 1024> buffer;
    std::stop_token cancellation;
};

int open_stream(archive*, void*) {
    return ARCHIVE_OK;
}

la_ssize_t read_stream(archive* reader, void* client_data, const void** buffer) {
    auto& context = *static_cast<StreamContext*>(client_data);
    if (context.cancellation.stop_requested()) {
        archive_set_error(reader, ECANCELED, "Extraction cancelled");
        return -1;
    }

    try {
        auto bytes = std::span<std::byte>(
            reinterpret_cast<std::byte*>(context.buffer.data()),
            context.buffer.size());
        const auto count = context.input->read(bytes);
        if (count > context.buffer.size()) {
            archive_set_error(reader, EOVERFLOW, "Archive input returned too many bytes");
            return -1;
        }
        *buffer = context.buffer.data();
        return static_cast<la_ssize_t>(count);
    } catch (const std::exception& error) {
        archive_set_error(reader, EIO, "%s", error.what());
        return -1;
    } catch (...) {
        archive_set_error(reader, EIO, "Unknown archive stream read failure");
        return -1;
    }
}

la_int64_t seek_stream(
    archive* reader,
    void* client_data,
    la_int64_t offset,
    int whence) {
    auto& context = *static_cast<StreamContext*>(client_data);
    try {
        SeekOrigin origin;
        switch (whence) {
        case SEEK_SET:
            origin = SeekOrigin::begin;
            break;
        case SEEK_CUR:
            origin = SeekOrigin::current;
            break;
        case SEEK_END:
            origin = SeekOrigin::end;
            break;
        default:
            archive_set_error(reader, EINVAL, "Invalid archive seek origin");
            return -1;
        }
        return static_cast<la_int64_t>(context.input->seek(offset, origin));
    } catch (const std::exception& error) {
        archive_set_error(reader, EINVAL, "%s", error.what());
        return -1;
    } catch (...) {
        archive_set_error(reader, EINVAL, "Unknown archive seek failure");
        return -1;
    }
}

int close_stream(archive*, void*) {
    return ARCHIVE_OK;
}

std::string archive_error(archive* value, std::string_view operation) {
    const char* detail = archive_error_string(value);
    std::string message(operation);
    if (detail != nullptr) {
        message += ": ";
        message += detail;
    }
    return message;
}

void require_archive_success(archive* value, int result, std::string_view operation) {
    if (result < ARCHIVE_WARN) {
        throw std::runtime_error(archive_error(value, operation));
    }
}

void add_byte_count(std::uint64_t& total, std::uint64_t count) {
    if (count > std::numeric_limits<std::uint64_t>::max() - total) {
        throw std::overflow_error("Extracted byte count exceeds supported range");
    }
    total += count;
}

void verify_archive_kind(archive* reader, ArchiveKind kind);

ArchiveReadPtr open_archive_reader(StreamContext& context) {
    ArchiveReadPtr reader(archive_read_new());
    if (!reader) {
        throw std::runtime_error("Could not allocate libarchive reader");
    }

    require_archive_success(reader.get(), archive_read_support_filter_all(reader.get()),
                            "Could not enable archive filters");
    require_archive_success(reader.get(), archive_read_support_format_zip(reader.get()),
                            "Could not enable ZIP support");
    require_archive_success(
        reader.get(),
        archive_read_support_format_zip_streamable(reader.get()),
        "Could not enable streamable ZIP support");
    require_archive_success(reader.get(), archive_read_support_format_7zip(reader.get()),
                            "Could not enable 7z support");
    require_archive_success(reader.get(), archive_read_support_format_rar(reader.get()),
                            "Could not enable RAR support");
    require_archive_success(reader.get(), archive_read_support_format_rar5(reader.get()),
                            "Could not enable RAR5 support");
    require_archive_success(reader.get(), archive_read_support_format_tar(reader.get()),
                            "Could not enable TAR support");
    require_archive_success(reader.get(), archive_read_support_format_raw(reader.get()),
                            "Could not enable raw-stream support");

    require_archive_success(
        reader.get(),
        archive_read_set_seek_callback(reader.get(), seek_stream),
        "Could not enable archive seeking");
    require_archive_success(
        reader.get(),
        archive_read_open(reader.get(), &context, open_stream, read_stream, close_stream),
        "Could not open archive stream");
    return reader;
}

std::optional<std::uint64_t> measure_archive_output(
    ArchiveInput& archive_input,
    StreamContext& context,
    ArchiveKind kind) {
    archive_input.seek(0, SeekOrigin::begin);
    auto reader = open_archive_reader(context);
    std::uint64_t total_bytes = 0;
    bool format_verified = false;
    archive_entry* entry = nullptr;
    int header_status = ARCHIVE_OK;
    while ((header_status = archive_read_next_header(reader.get(), &entry)) == ARCHIVE_OK) {
        if (context.cancellation.stop_requested()) {
            return std::nullopt;
        }
        if (!format_verified) {
            verify_archive_kind(reader.get(), kind);
            format_verified = true;
        }

        const auto entry_type = archive_entry_filetype(entry);
        if ((entry_type != AE_IFREG && entry_type != AE_IFDIR) ||
            archive_entry_hardlink(entry) != nullptr) {
            throw std::runtime_error("Archive contains an unsupported link or special file");
        }

        if (entry_type == AE_IFDIR) {
            require_archive_success(
                reader.get(),
                archive_read_data_skip(reader.get()),
                "Could not skip archive directory data");
        } else if (archive_entry_size_is_set(entry) != 0) {
            const auto entry_size = archive_entry_size(entry);
            if (entry_size < 0) {
                throw std::runtime_error("Archive entry has an invalid size");
            }
            add_byte_count(total_bytes, static_cast<std::uint64_t>(entry_size));
            require_archive_success(
                reader.get(),
                archive_read_data_skip(reader.get()),
                "Could not scan archive entry");
        } else {
            const void* block = nullptr;
            size_t block_size = 0;
            la_int64_t block_offset = 0;
            int data_status = ARCHIVE_OK;
            while ((data_status = archive_read_data_block(
                        reader.get(), &block, &block_size, &block_offset)) == ARCHIVE_OK) {
                if (context.cancellation.stop_requested()) {
                    return std::nullopt;
                }
                add_byte_count(total_bytes, static_cast<std::uint64_t>(block_size));
            }
            if (data_status != ARCHIVE_EOF) {
                throw std::runtime_error(
                    archive_error(reader.get(), "Could not scan archive entry"));
            }
        }
    }

    if (header_status != ARCHIVE_EOF) {
        throw std::runtime_error(
            archive_error(reader.get(), "Could not read archive headers"));
    }
    if (!format_verified) {
        verify_archive_kind(reader.get(), kind);
    }
    return total_bytes;
}

std::string gzip_output_name(std::string_view archive_name) {
    const auto separator = archive_name.find_last_of("/\\");
    auto name = std::string(separator == std::string_view::npos
                                ? archive_name
                                : archive_name.substr(separator + 1));
    if (name.ends_with(".gzip")) {
        name.resize(name.size() - 5);
    } else if (name.ends_with(".gz")) {
        name.resize(name.size() - 3);
    }
    if (name.empty() || name == "." || name == "..") {
        throw std::invalid_argument("Gzip archive must have a usable filename");
    }
    return name;
}

std::filesystem::path safe_relative_path(const char* entry_name) {
    if (entry_name == nullptr || *entry_name == '\0') {
        throw std::runtime_error("Archive entry has an empty pathname");
    }

    const std::filesystem::path relative(entry_name);
    if (relative.is_absolute() || relative.has_root_name()) {
        throw std::runtime_error("Archive entry uses an absolute pathname");
    }
    for (const auto& component : relative) {
        if (component == "..") {
            throw std::runtime_error("Archive entry contains a traversal component");
        }
    }
    const auto normalized = relative.lexically_normal();
    if (normalized.empty() || normalized == ".") {
        throw std::runtime_error("Archive entry has no output path");
    }
    return normalized;
}

void verify_archive_kind(archive* reader, ArchiveKind kind) {
    const int format = archive_format(reader) & ARCHIVE_FORMAT_BASE_MASK;
    const int filter = archive_filter_code(reader, 0);

    const bool matches =
        (kind == ArchiveKind::zip && format == ARCHIVE_FORMAT_ZIP) ||
        (kind == ArchiveKind::seven_zip && format == ARCHIVE_FORMAT_7ZIP) ||
        (kind == ArchiveKind::gzip && format == ARCHIVE_FORMAT_RAW &&
         filter == ARCHIVE_FILTER_GZIP) ||
        (kind == ArchiveKind::rar &&
         (format == ARCHIVE_FORMAT_RAR || format == ARCHIVE_FORMAT_RAR_V5)) ||
        (kind == ArchiveKind::tar && format == ARCHIVE_FORMAT_TAR &&
         filter == ARCHIVE_FILTER_NONE) ||
        (kind == ArchiveKind::tar_gzip && format == ARCHIVE_FORMAT_TAR &&
         filter == ARCHIVE_FILTER_GZIP);
    if (!matches) {
        throw std::runtime_error("Stream contents do not match the requested archive format");
    }
}

class LibarchiveExtractor final : public ArchiveExtractor {
public:
    explicit LibarchiveExtractor(ArchiveKind kind) : kind_(kind) {}

    ExtractionResult extract(
        ArchiveInput& archive_input,
        const std::filesystem::path& destination_directory,
        std::string_view archive_name,
        std::stop_token cancellation) override {
        return extract(
            archive_input, destination_directory, archive_name, cancellation, {});
    }

    ExtractionResult extract(
        ArchiveInput& archive_input,
        const std::filesystem::path& destination_directory,
        std::string_view archive_name,
        std::stop_token cancellation,
        const ExtractionProgressCallback& progress) override {
        if (cancellation.stop_requested()) {
            return {ExtractionStatus::cancelled};
        }

        std::filesystem::create_directories(destination_directory);
        const auto destination = std::filesystem::canonical(destination_directory);

        StreamContext context{&archive_input, {}, cancellation};
        const auto total_bytes = measure_archive_output(archive_input, context, kind_);
        if (!total_bytes) {
            return {ExtractionStatus::cancelled};
        }
        archive_input.seek(0, SeekOrigin::begin);
        auto reader = open_archive_reader(context);

        ArchiveWritePtr writer(archive_write_disk_new());
        if (!writer) {
            throw std::runtime_error("Could not allocate libarchive disk writer");
        }

        constexpr int extraction_options =
            ARCHIVE_EXTRACT_TIME |
            ARCHIVE_EXTRACT_SAFE_WRITES |
            ARCHIVE_EXTRACT_SECURE_NODOTDOT |
            ARCHIVE_EXTRACT_SECURE_SYMLINKS |
            ARCHIVE_EXTRACT_NO_OVERWRITE;
        require_archive_success(
            writer.get(),
            archive_write_disk_set_options(writer.get(), extraction_options),
            "Could not configure safe extraction");
        require_archive_success(
            writer.get(),
            archive_write_disk_set_standard_lookup(writer.get()),
            "Could not configure archive ownership lookup");

        bool format_verified = false;
        std::uint64_t total_extracted_bytes = 0;
        archive_entry* entry = nullptr;
        int header_status = ARCHIVE_OK;
        while ((header_status = archive_read_next_header(reader.get(), &entry)) == ARCHIVE_OK) {
            if (cancellation.stop_requested()) {
                return {ExtractionStatus::cancelled, total_extracted_bytes};
            }
            if (!format_verified) {
                verify_archive_kind(reader.get(), kind_);
                format_verified = true;
            }

            const auto entry_type = archive_entry_filetype(entry);
            if ((entry_type != AE_IFREG && entry_type != AE_IFDIR) ||
                archive_entry_hardlink(entry) != nullptr) {
                throw std::runtime_error("Archive contains an unsupported link or special file");
            }
            const bool entry_size_is_known = archive_entry_size_is_set(entry) != 0;
            const auto entry_size_signed = entry_size_is_known
                                               ? archive_entry_size(entry)
                                               : la_int64_t{0};
            if (entry_size_signed < 0) {
                throw std::runtime_error("Archive entry has an invalid size");
            }
            const auto entry_size = static_cast<std::uint64_t>(entry_size_signed);
            std::uint64_t entry_bytes_extracted = 0;

            std::string output_path;
            std::string progress_entry_name;
            if (kind_ == ArchiveKind::gzip) {
                progress_entry_name = gzip_output_name(archive_name);
                output_path = (destination / progress_entry_name).string();
            } else {
                const char* entry_name = archive_entry_pathname(entry);
                const auto relative_path = safe_relative_path(entry_name);
                progress_entry_name = relative_path.generic_string();
                output_path = (destination / relative_path).string();
            }
            archive_entry_set_pathname(entry, output_path.c_str());

            require_archive_success(
                writer.get(),
                archive_write_header(writer.get(), entry),
                "Could not create extracted entry");
            if (progress) {
                progress({total_extracted_bytes, *total_bytes, progress_entry_name});
            }

            if (entry_type == AE_IFDIR) {
                require_archive_success(
                    reader.get(),
                    archive_read_data_skip(reader.get()),
                    "Could not skip archive directory data");
                require_archive_success(
                    writer.get(),
                    archive_write_finish_entry(writer.get()),
                    "Could not finish extracted directory");
                continue;
            }

            const void* block = nullptr;
            size_t block_size = 0;
            la_int64_t block_offset = 0;
            int data_status = ARCHIVE_OK;
            while ((data_status = archive_read_data_block(
                        reader.get(), &block, &block_size, &block_offset)) == ARCHIVE_OK) {
                if (cancellation.stop_requested()) {
                    return {ExtractionStatus::cancelled, total_extracted_bytes};
                }
                require_archive_success(
                    writer.get(),
                    archive_write_data_block(writer.get(), block, block_size, block_offset),
                    "Could not write extracted data");
                if (entry_size_is_known) {
                    if (block_offset < 0) {
                        throw std::runtime_error("Archive entry has an invalid data offset");
                    }
                    const auto block_start = static_cast<std::uint64_t>(block_offset);
                    if (block_size > std::numeric_limits<std::uint64_t>::max() - block_start) {
                        throw std::overflow_error("Archive entry size exceeds supported range");
                    }
                    const auto block_end =
                        block_start + static_cast<std::uint64_t>(block_size);
                    if (block_end > entry_size) {
                        throw std::runtime_error("Archive entry data exceeds its declared size");
                    }
                    if (block_end > entry_bytes_extracted) {
                        add_byte_count(
                            total_extracted_bytes, block_end - entry_bytes_extracted);
                        entry_bytes_extracted = block_end;
                    }
                } else {
                    add_byte_count(
                        total_extracted_bytes, static_cast<std::uint64_t>(block_size));
                    add_byte_count(
                        entry_bytes_extracted, static_cast<std::uint64_t>(block_size));
                }
                if (progress) {
                    progress({total_extracted_bytes, *total_bytes, progress_entry_name});
                }
            }
            if (data_status != ARCHIVE_EOF) {
                throw std::runtime_error(archive_error(reader.get(), "Could not read archive data"));
            }
            if (entry_size_is_known && entry_bytes_extracted < entry_size) {
                add_byte_count(
                    total_extracted_bytes, entry_size - entry_bytes_extracted);
                entry_bytes_extracted = entry_size;
                if (progress) {
                    progress({total_extracted_bytes, *total_bytes, progress_entry_name});
                }
            }
            require_archive_success(
                writer.get(),
                archive_write_finish_entry(writer.get()),
                "Could not finish extracted entry");
        }

        if (header_status != ARCHIVE_EOF) {
            throw std::runtime_error(archive_error(reader.get(), "Could not read archive headers"));
        }
        if (!format_verified) {
            verify_archive_kind(reader.get(), kind_);
        }

        require_archive_success(writer.get(), archive_write_close(writer.get()),
                                "Could not close extracted files");
        return {ExtractionStatus::completed, total_extracted_bytes};
    }

private:
    ArchiveKind kind_;
};

}

void register_builtin_extractors(ExtractorRegistry& registry) {
    registry.register_extractor("zip", [] {
        return std::make_unique<LibarchiveExtractor>(ArchiveKind::zip);
    });
    registry.register_extractor("gzip", [] {
        return std::make_unique<LibarchiveExtractor>(ArchiveKind::gzip);
    });
    registry.register_extractor("7z", [] {
        return std::make_unique<LibarchiveExtractor>(ArchiveKind::seven_zip);
    });
    registry.register_extractor("rar", [] {
        return std::make_unique<LibarchiveExtractor>(ArchiveKind::rar);
    });
    registry.register_extractor("tar", [] {
        return std::make_unique<LibarchiveExtractor>(ArchiveKind::tar);
    });
    registry.register_extractor("tar.gz", [] {
        return std::make_unique<LibarchiveExtractor>(ArchiveKind::tar_gzip);
    });
}

}
