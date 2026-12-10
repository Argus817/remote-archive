#include "remote_archive/archive_catalog.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void write_signature(
    const std::filesystem::path& path,
    const std::vector<std::uint8_t>& signature) {
    std::ofstream output(path, std::ios::binary);
    if (!output) {
        throw std::runtime_error("Could not create signature fixture");
    }
    output.write(
        reinterpret_cast<const char*>(signature.data()),
        static_cast<std::streamsize>(signature.size()));
}

bool has_archive(
    const std::vector<remote_archive::catalog::ArchiveRecord>& archives,
    const std::string& path,
    const std::string& format) {
    for (const auto& archive : archives) {
        if (archive.archive_path == path && archive.format_id == format) {
            return true;
        }
    }
    return false;
}

}

int main() {
    const auto suffix =
        std::chrono::steady_clock::now().time_since_epoch().count();
    const auto root =
        std::filesystem::current_path() /
        ("remote_archive_catalog_test_" + std::to_string(suffix));
    std::filesystem::create_directories(root);

    try {
        write_signature(root / "wrong.ZIP", {0x1f, 0x8b, 0x08, 0x00});
        write_signature(root / "standalone.TAR.GZ", {0x1f, 0x8b, 0x08, 0x00});
        write_signature(root / "misleading.tgz", {0x1f, 0x8b, 0x08});
        write_signature(root / "collision.bin", {'P', 'K', 0x03, 0x04});
        write_signature(
            root / "collision.zip",
            {0x37, 0x7a, 0xbc, 0xaf, 0x27, 0x1c});
        write_signature(
            root / "rar4.data",
            {'R', 'a', 'r', '!', 0x1a, 0x07, 0x00});
        write_signature(
            root / "rar5.data",
            {'R', 'a', 'r', '!', 0x1a, 0x07, 0x01, 0x00});
        write_signature(root / "valid.GZIP", {0x1f, 0x8b, 0x08});
        write_signature(root / "unknown.bin", {'n', 'o', 't', ' ', 'a', 'n'});

        std::vector<std::uint8_t> tar_header(512);
        tar_header[257] = 'u';
        tar_header[258] = 's';
        tar_header[259] = 't';
        tar_header[260] = 'a';
        tar_header[261] = 'r';
        write_signature(root / "tar.data", tar_header);

        const auto archives =
            remote_archive::catalog::scan_and_repair_archive_root(root);
        if (!has_archive(archives, "wrong.gz", "gzip") ||
            !has_archive(archives, "standalone.gz", "gzip") ||
            !has_archive(archives, "misleading.gz", "gzip") ||
            !has_archive(archives, "collision_1.zip", "zip") ||
            !has_archive(archives, "collision.7z", "7z") ||
            !has_archive(archives, "rar4.rar", "rar") ||
            !has_archive(archives, "rar5.rar", "rar") ||
            !has_archive(archives, "tar.tar", "tar") ||
            !has_archive(archives, "valid.GZIP", "gzip") ||
            archives.size() != 9) {
            throw std::runtime_error("Signature catalog or extension repair failed");
        }
        if (std::filesystem::exists(root / "wrong.ZIP") ||
            std::filesystem::exists(root / "standalone.TAR.GZ") ||
        std::filesystem::exists(root / "misleading.tgz") ||
            std::filesystem::exists(root / "collision.bin") ||
            std::filesystem::exists(root / "rar4.data") ||
            std::filesystem::exists(root / "rar5.data") ||
            std::filesystem::exists(root / "tar.data") ||
            !std::filesystem::exists(root / "unknown.bin")) {
            throw std::runtime_error("Archive rename or unsupported-file policy failed");
        }

        std::filesystem::remove_all(root);
    } catch (...) {
        std::filesystem::remove_all(root);
        throw;
    }

    std::cout << "Archive catalog tests passed\n";
}
