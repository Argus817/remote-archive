#include "remote_archive/archive_catalog.hpp"
#include "remote_archive/network/protocol.hpp"

#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

namespace {

std::uint16_t parse_port(const char* text) {
    unsigned int value = 0;
    const std::string input(text);
    const auto [end, error] =
        std::from_chars(input.data(), input.data() + input.size(), value);
    if (error != std::errc{} || end != input.data() + input.size() ||
        value == 0 || value > std::numeric_limits<std::uint16_t>::max()) {
        throw std::invalid_argument("Port must be an integer from 1 to 65535");
    }
    return static_cast<std::uint16_t>(value);
}

bool is_within_root(
    const std::filesystem::path& root,
    const std::filesystem::path& candidate) {
    auto root_part = root.begin();
    auto candidate_part = candidate.begin();
    for (; root_part != root.end(); ++root_part, ++candidate_part) {
        if (candidate_part == candidate.end() || *candidate_part != *root_part) {
            return false;
        }
    }
    return true;
}

std::filesystem::path resolve_archive(
    const std::filesystem::path& root,
    const remote_archive::network::ArchiveRequest& request) {
    if (request.format_id != "zip" &&
        request.format_id != "gzip" &&
        request.format_id != "7z" &&
        request.format_id != "rar" &&
        request.format_id != "tar" &&
        request.format_id != "tar.gz") {
        throw std::invalid_argument("Unsupported archive format");
    }
    if (request.archive_path.find('\0') != std::string::npos) {
        throw std::invalid_argument("Archive path contains a null byte");
    }

    const std::filesystem::path relative(request.archive_path);
    if (relative.empty() || relative.is_absolute() || relative.has_root_name()) {
        throw std::invalid_argument("Archive path must be relative to the configured root");
    }
    for (const auto& component : relative) {
        if (component == "." || component == "..") {
            throw std::invalid_argument("Archive path cannot contain traversal components");
        }
    }

    const auto archive_path = std::filesystem::canonical(root / relative);
    if (!is_within_root(root, archive_path) ||
        !std::filesystem::is_regular_file(archive_path)) {
        throw std::invalid_argument("Requested archive is not available");
    }
    return archive_path;
}

void stream_archive_ranges(
    remote_archive::network::TcpSocket& socket,
    std::ifstream& input,
    std::uint64_t archive_size) {
    std::array<char, 64 * 1024> buffer{};
    for (;;) {
        const auto range = remote_archive::network::read_range_request(socket);
        if (range.offset > archive_size ||
            range.length > archive_size - range.offset) {
            throw std::invalid_argument("Requested archive range is out of bounds");
        }

        input.clear();
        input.seekg(static_cast<std::streamoff>(range.offset), std::ios::beg);
        if (!input) {
            throw std::runtime_error("Could not seek to requested archive range");
        }
        input.read(buffer.data(), static_cast<std::streamsize>(range.length));
        if (input.gcount() != static_cast<std::streamsize>(range.length)) {
            throw std::runtime_error("Archive ended before the requested range");
        }

        boost::asio::write(
            socket, boost::asio::buffer(buffer.data(), range.length));
    }
}

void serve_client(
    remote_archive::network::TcpSocket& socket,
    const std::filesystem::path& root,
    const std::vector<std::uint8_t>& encoded_listing) {
    using remote_archive::network::ResponseStatus;
    const auto request = remote_archive::network::read_request(socket);

    if (request.operation == remote_archive::network::RequestOperation::list_archives) {
        remote_archive::network::write_response(
            socket, ResponseStatus::ok, encoded_listing.size());
        boost::asio::write(socket, boost::asio::buffer(encoded_listing));
        return;
    }

    std::filesystem::path archive_path;
    std::uint64_t archive_size = 0;
    std::ifstream input;
    try {
        archive_path = resolve_archive(root, request);
        input.open(archive_path, std::ios::binary);
        if (!input) {
            throw std::runtime_error("Could not open requested archive");
        }
        input.seekg(0, std::ios::end);
        const auto end = input.tellg();
        if (end == std::ifstream::pos_type(-1)) {
            throw std::runtime_error("Could not determine archive size");
        }
        archive_size = static_cast<std::uint64_t>(static_cast<std::streamoff>(end));
        input.seekg(0, std::ios::beg);
        if (!input) {
            throw std::runtime_error("Could not rewind requested archive");
        }
    } catch (const std::invalid_argument&) {
        remote_archive::network::write_response(
            socket, ResponseStatus::invalid_request, 0);
        return;
    } catch (const std::exception&) {
        remote_archive::network::write_response(
            socket, ResponseStatus::unavailable, 0);
        return;
    }

    remote_archive::network::write_response(socket, ResponseStatus::ok, archive_size);
    stream_archive_ranges(socket, input, archive_size);
}

}

int main(int argc, char* argv[]) {
    if (argc != 4) {
        std::cerr << "Usage: remote_archive_server <archive-root> <listen-address> <port>\n";
        return 2;
    }

    try {
        const auto root = std::filesystem::canonical(argv[1]);
        if (!std::filesystem::is_directory(root)) {
            throw std::invalid_argument("Archive root must be a directory");
        }
        const auto archives =
            remote_archive::catalog::scan_and_repair_archive_root(root);
        const auto encoded_listing =
            remote_archive::network::encode_archive_listing(archives);
        const auto address = boost::asio::ip::make_address(argv[2]);
        const auto port = parse_port(argv[3]);

        boost::asio::io_context context;
        boost::asio::ip::tcp::acceptor acceptor(
            context, boost::asio::ip::tcp::endpoint(address, port));
        std::cout << "Indexed " << archives.size() << " supported archive(s).\n"
                  << "Listening on " << address << ':' << port << '\n';

        for (;;) {
            remote_archive::network::TcpSocket socket(context);
            acceptor.accept(socket);
            try {
                serve_client(socket, root, encoded_listing);
            } catch (const boost::system::system_error& error) {
                if (error.code() != boost::asio::error::eof &&
                    error.code() != boost::asio::error::connection_reset) {
                    std::cerr << "Request failed: " << error.what() << '\n';
                }
            } catch (const std::exception& error) {
                std::cerr << "Request failed: " << error.what() << '\n';
            }
        }
    } catch (const std::exception& error) {
        std::cerr << "Server error: " << error.what() << '\n';
        return 1;
    }
}