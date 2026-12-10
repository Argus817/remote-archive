#include "remote_archive/archive_catalog.hpp"
#include "remote_archive/extraction/archive_extractors.hpp"

#include <archive.h>
#include <archive_entry.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>

namespace {

struct WriterDeleter {
    void operator()(archive* value) const noexcept {
        archive_write_free(value);
    }
};

struct EntryDeleter {
    void operator()(archive_entry* value) const noexcept {
        archive_entry_free(value);
    }
};

class FileArchiveInput final : public remote_archive::extraction::ArchiveInput {
public:
    explicit FileArchiveInput(const std::filesystem::path& path)
        : input_(path, std::ios::binary), size_(std::filesystem::file_size(path)) {
        if (!input_) {
            throw std::runtime_error("Could not open test archive for extraction");
        }
    }

    std::size_t read(std::span<std::byte> destination) override {
        const auto count = static_cast<std::streamsize>(
            std::min<std::uint64_t>(destination.size(), size_ - position_));
        if (count == 0) {
            return 0;
        }
        input_.read(reinterpret_cast<char*>(destination.data()), count);
        const auto bytes_read = input_.gcount();
        if (bytes_read <= 0) {
            throw std::runtime_error("Failed to read test archive");
        }
        position_ += static_cast<std::uint64_t>(bytes_read);
        return static_cast<std::size_t>(bytes_read);
    }

    std::uint64_t seek(
        std::int64_t offset,
        remote_archive::extraction::SeekOrigin origin) override {
        std::uint64_t base = 0;
        switch (origin) {
        case remote_archive::extraction::SeekOrigin::begin:
            base = 0;
            break;
        case remote_archive::extraction::SeekOrigin::current:
            base = position_;
            break;
        case remote_archive::extraction::SeekOrigin::end:
            base = size_;
            break;
        }

        std::uint64_t target = base;
        if (offset >= 0) {
            const auto distance = static_cast<std::uint64_t>(offset);
            if (distance > size_ - base) {
                throw std::out_of_range("Seek is past the end of the test archive");
            }
            target += distance;
        } else {
            const auto distance = static_cast<std::uint64_t>(-(offset + 1)) + 1;
            if (distance > base) {
                throw std::out_of_range("Seek is before the start of the test archive");
            }
            target -= distance;
        }

        input_.clear();
        input_.seekg(static_cast<std::streamoff>(target), std::ios::beg);
        if (!input_) {
            throw std::runtime_error("Could not seek within test archive");
        }
        position_ = target;
        return position_;
    }

    [[nodiscard]] std::uint64_t size() const noexcept override {
        return size_;
    }

private:
    std::ifstream input_;
    std::uint64_t size_;
    std::uint64_t position_ = 0;
};

void require_success(archive* writer, int result, const std::string& operation) {
    if (result < ARCHIVE_WARN) {
        const char* detail = archive_error_string(writer);
        throw std::runtime_error(operation + (detail ? ": " + std::string(detail) : ""));
    }
}

void create_archive(const std::filesystem::path& path, const std::string& format) {
    std::unique_ptr<archive, WriterDeleter> writer(archive_write_new());
    if (!writer) {
        throw std::runtime_error("Could not allocate test archive writer");
    }

    if (format == "zip") {
        require_success(writer.get(), archive_write_set_format_zip(writer.get()),
                        "Could not select ZIP format");
    } else if (format == "7z") {
        require_success(writer.get(), archive_write_set_format_7zip(writer.get()),
                        "Could not select 7z format");
    } else if (format == "tar" || format == "tar.gz") {
        if (format == "tar.gz") {
            require_success(writer.get(), archive_write_add_filter_gzip(writer.get()),
                            "Could not select gzip filter");
        }
        require_success(writer.get(), archive_write_set_format_ustar(writer.get()),
                        "Could not select TAR format");
    } else {
        require_success(writer.get(), archive_write_add_filter_gzip(writer.get()),
                        "Could not select gzip filter");
        require_success(writer.get(), archive_write_set_format_raw(writer.get()),
                        "Could not select raw format");
    }
    require_success(writer.get(), archive_write_open_filename(writer.get(), path.string().c_str()),
                    "Could not open test archive");

    std::unique_ptr<archive_entry, EntryDeleter> entry(archive_entry_new());
    if (!entry) {
        throw std::runtime_error("Could not allocate test archive entry");
    }
    if (format == "tar" || format == "tar.gz") {
        archive_entry_set_pathname(entry.get(), "empty-directory");
        archive_entry_set_filetype(entry.get(), AE_IFDIR);
        archive_entry_set_perm(entry.get(), 0755);
        archive_entry_set_size(entry.get(), 0);
        require_success(writer.get(), archive_write_header(writer.get(), entry.get()),
                        "Could not write test directory header");
        require_success(writer.get(), archive_write_finish_entry(writer.get()),
                        "Could not finish test directory entry");
    }

    archive_entry_set_pathname(entry.get(), "payload.txt");
    archive_entry_set_filetype(entry.get(), AE_IFREG);
    archive_entry_set_perm(entry.get(), 0644);
    archive_entry_set_size(entry.get(), 5);
    require_success(writer.get(), archive_write_header(writer.get(), entry.get()),
                    "Could not write test archive header");
    if (archive_write_data(writer.get(), "hello", 5) != 5) {
        throw std::runtime_error("Could not write test archive contents");
    }
    require_success(writer.get(), archive_write_finish_entry(writer.get()),
                    "Could not finish test archive entry");
    require_success(writer.get(), archive_write_close(writer.get()),
                    "Could not close test archive");
}

void verify_extraction(
    remote_archive::extraction::ExtractorRegistry& registry,
    const std::filesystem::path& root,
    const std::string& format,
    const std::string& archive_filename,
    const std::filesystem::path& expected_relative_path) {
    const auto archive_path = root / archive_filename;
    const auto destination = root / (format + "_output");
    create_archive(archive_path, format);

    FileArchiveInput input(archive_path);
    auto extractor = registry.create(format);
    std::uint64_t reported_total_bytes = 0;
    const auto result = extractor->extract(
        input,
        destination,
        archive_filename,
        std::stop_token{},
        [&](const remote_archive::extraction::ExtractionProgress& progress) {
            reported_total_bytes = progress.total_bytes;
        });
    if (result.status != remote_archive::extraction::ExtractionStatus::completed ||
        result.bytes_extracted != 5 || reported_total_bytes != 5) {
        throw std::runtime_error("Test extraction byte totals were incorrect");
    }

    std::ifstream output(destination / expected_relative_path, std::ios::binary);
    if (!output) {
        throw std::runtime_error("Expected extracted file was not created");
    }
    std::string contents(
        (std::istreambuf_iterator<char>(output)),
        std::istreambuf_iterator<char>());
    if (contents != "hello") {
        throw std::runtime_error("Extracted file contents did not match");
    }
    if ((format == "tar" || format == "tar.gz") &&
        !std::filesystem::is_directory(destination / "empty-directory")) {
        throw std::runtime_error("Expected extracted directory was not created");
    }
}

void verify_rar_rejects_non_rar(
    remote_archive::extraction::ExtractorRegistry& registry,
    const std::filesystem::path& root) {
    FileArchiveInput input(root / "test.zip");
    auto extractor = registry.create("rar");
    bool rejected = false;
    try {
        (void)extractor->extract(
            input, root / "rar_output", "test.zip", std::stop_token{});
    } catch (const std::runtime_error&) {
        rejected = true;
    }
    if (!rejected) {
        throw std::runtime_error("RAR extractor accepted a ZIP archive");
    }
}

}

int main() {
    using remote_archive::extraction::ExtractorRegistry;

    const auto unique_suffix =
        std::chrono::steady_clock::now().time_since_epoch().count();
    const auto root =
        std::filesystem::current_path() /
        ("remote_archive_extractor_test_" + std::to_string(unique_suffix));
    std::filesystem::create_directories(root);

    try {
        ExtractorRegistry registry;
        remote_archive::extraction::register_builtin_extractors(registry);

        verify_extraction(registry, root, "zip", "test.zip", "payload.txt");
        verify_extraction(registry, root, "gzip", "payload.txt.gz", "payload.txt");
        verify_extraction(registry, root, "7z", "test.7z", "payload.txt");
        verify_extraction(registry, root, "tar", "test.tar", "payload.txt");
        verify_extraction(registry, root, "tar.gz", "test.tar.gz", "payload.txt");

        const auto catalog_root = root / "catalog";
        std::filesystem::create_directories(catalog_root);
        create_archive(catalog_root / "catalog.tar.gz", "tar.gz");
        const auto catalog =
            remote_archive::catalog::scan_and_repair_archive_root(catalog_root);
        bool found_tar_gzip = false;
        for (const auto& archive : catalog) {
            if (archive.archive_path == "catalog.tar.gz" &&
                archive.format_id == "tar.gz") {
                found_tar_gzip = true;
                break;
            }
        }
        if (!found_tar_gzip) {
            throw std::runtime_error("TAR.GZ catalog detection failed");
        }

        verify_rar_rejects_non_rar(registry, root);

        std::filesystem::remove_all(root);
    } catch (...) {
        std::filesystem::remove_all(root);
        throw;
    }

    std::cout << "Archive extraction tests passed\n";
}
