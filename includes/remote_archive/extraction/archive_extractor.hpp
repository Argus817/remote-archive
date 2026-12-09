#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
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
};

class ArchiveExtractor {
public:
    virtual ~ArchiveExtractor() = default;

    virtual ExtractionResult extract(
        ArchiveInput& archive_input,
        const std::filesystem::path& destination_directory,
        std::string_view archive_name,
        std::stop_token cancellation) = 0;
};

}
