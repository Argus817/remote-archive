#pragma once

#include "remote_archive/archive_catalog.hpp"
#include "remote_archive/extraction/archive_extractor.hpp"

#include <cstdint>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>

namespace remote_archive::client {

class ConnectionError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

std::vector<catalog::ArchiveRecord> list_archives(
    const std::string& host,
    const std::string& port);

std::uint64_t extract_archive(
    const std::string& host,
    const std::string& port,
    const std::string& format,
    const std::filesystem::path& archive_path,
    const std::filesystem::path& destination = {},
    const extraction::ExtractionProgressCallback& progress = {});

}
