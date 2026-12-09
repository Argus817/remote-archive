#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace remote_archive::catalog {

struct ArchiveRecord {
    std::string format_id;
    std::string archive_path;
};

std::vector<ArchiveRecord> scan_and_repair_archive_root(
    const std::filesystem::path& root);

}
