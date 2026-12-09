#include "remote_archive/network/protocol.hpp"

#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {

void expect_rejected(const std::vector<std::uint8_t>& payload) {
    try {
        (void)remote_archive::network::decode_archive_listing(payload);
    } catch (const std::runtime_error&) {
        return;
    }
    throw std::runtime_error("Malformed listing was accepted");
}

}

int main() {
    using remote_archive::network::ArchiveRecord;

    const std::vector<ArchiveRecord> expected{
        {"zip", "documents/archive.zip"},
        {"7z", "backups/archive.7z"},
        {"gzip", "logs/current.log.gz"},
        {"rar", "backups/archive.rar"},
        {"tar", "source/archive.tar"},
        {"tar.gz", "source/archive.tar.gz"}};
    const auto encoded = remote_archive::network::encode_archive_listing(expected);
    const auto decoded = remote_archive::network::decode_archive_listing(encoded);
    if (decoded.size() != expected.size()) {
        throw std::runtime_error("Archive listing size did not round-trip");
    }
    for (std::size_t index = 0; index < expected.size(); ++index) {
        if (decoded[index].format_id != expected[index].format_id ||
            decoded[index].archive_path != expected[index].archive_path) {
            throw std::runtime_error("Archive listing entry did not round-trip");
        }
    }

    expect_rejected({});
    expect_rejected({0, 0, 0, 1});

    std::cout << "Archive listing tests passed\n";
}
