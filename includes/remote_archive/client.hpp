#pragma once

#include "remote_archive/archive_catalog.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace remote_archive::client {

std::vector<catalog::ArchiveRecord> list_archives(
    const std::string& host,
    const std::string& port);

void extract_archive(
    const std::string& host,
    const std::string& port,
    const std::string& format,
    const std::filesystem::path& archive_path,
    const std::filesystem::path& destination);

}
