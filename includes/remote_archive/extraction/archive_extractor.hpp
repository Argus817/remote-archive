#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <stop_token>
#include <string_view>

namespace remote_archive::extraction {

enum class SeekOrigin {
    begin,
    current,
    end
};

class ArchiveInput {
public:
    virtual ~ArchiveInput() = default;

    virtual std::size_t read(std::span<std::byte> destination) = 0;
    virtual std::uint64_t seek(std::int64_t offset, SeekOrigin origin) = 0;
    [[nodiscard]] virtual std::uint64_t size() const noexcept = 0;
};

enum class ExtractionStatus {
    completed,
    cancelled
};

struct ExtractionResult {
    ExtractionStatus status;
    std::uint64_t bytes_extracted = 0;
};

struct ExtractionProgress {
    std::uint64_t bytes_extracted;
    std::uint64_t total_bytes;
    std::string_view entry_name;
};

using ExtractionProgressCallback = std::function<void(const ExtractionProgress&)>;

class ArchiveExtractor {
public:
    virtual ~ArchiveExtractor() = default;

    virtual ExtractionResult extract(
        ArchiveInput& archive_input,
        const std::filesystem::path& destination_directory,
        std::string_view archive_name,
        std::stop_token cancellation) = 0;

    virtual ExtractionResult extract(
        ArchiveInput& archive_input,
        const std::filesystem::path& destination_directory,
        std::string_view archive_name,
        std::stop_token cancellation,
        const ExtractionProgressCallback& progress) {
        (void)progress;
        return extract(
            archive_input, destination_directory, archive_name, cancellation);
    }
};

}
