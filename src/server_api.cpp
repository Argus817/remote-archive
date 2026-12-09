#include "remote_archive/server.hpp"

#include "remote_archive/archive_catalog.hpp"
#include "remote_archive/network/protocol.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace remote_archive::server {
namespace {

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
    const network::ArchiveRequest& request) {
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
    network::TcpSocket& socket,
    std::ifstream& input,
    std::uint64_t archive_size) {
    std::array<char, network::max_range_length> buffer{};
    for (;;) {
        const auto range = network::read_range_request(socket);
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
    network::TcpSocket& socket,
    const std::filesystem::path& root,
    const std::vector<std::uint8_t>& encoded_listing) {
    using network::ResponseStatus;
    const auto request = network::read_request(socket);

    if (request.operation == network::RequestOperation::list_archives) {
        network::write_response(socket, ResponseStatus::ok, encoded_listing.size());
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
        network::write_response(socket, ResponseStatus::invalid_request, 0);
        return;
    } catch (const std::exception&) {
        network::write_response(socket, ResponseStatus::unavailable, 0);
        return;
    }

    network::write_response(socket, ResponseStatus::ok, archive_size);
    stream_archive_ranges(socket, input, archive_size);
}

void report_request_error(const ServerConfig& config, std::string_view message) {
    if (config.on_log) {
        config.on_log(message);
        return;
    }
    throw std::runtime_error(std::string(message));
}

}

void run_server(const ServerConfig& config, std::stop_token stop_token) {
    if (config.port == 0) {
        throw std::invalid_argument("Server port must be from 1 to 65535");
    }
    if (stop_token.stop_requested()) {
        return;
    }

    const auto root = std::filesystem::canonical(config.archive_root);
    if (!std::filesystem::is_directory(root)) {
        throw std::invalid_argument("Archive root must be a directory");
    }
    const auto archives = catalog::scan_and_repair_archive_root(root);
    const auto encoded_listing = network::encode_archive_listing(archives);
    const auto address = boost::asio::ip::make_address(config.listen_address);

    boost::asio::io_context context;
    boost::asio::ip::tcp::acceptor acceptor(
        context, boost::asio::ip::tcp::endpoint(address, config.port));

    if (config.on_log) {
        const auto message =
            "Indexed " + std::to_string(archives.size()) +
            " supported archive(s).\nListening on " + address.to_string() +
            ':' + std::to_string(config.port);
        config.on_log(message);
    }

    std::stop_callback stop_callback(stop_token, [&context] {
        context.stop();
    });

    std::function<void()> accept_next;
    accept_next = [&] {
        acceptor.async_accept(
            [&](const boost::system::error_code& error, network::TcpSocket socket) {
                if (error) {
                    if (stop_token.stop_requested() ||
                        error == boost::asio::error::operation_aborted) {
                        return;
                    }
                    throw boost::system::system_error(error);
                }

                try {
                    serve_client(socket, root, encoded_listing);
                } catch (const boost::system::system_error& request_error) {
                    if (request_error.code() != boost::asio::error::eof &&
                        request_error.code() != boost::asio::error::connection_reset) {
                        report_request_error(config, request_error.what());
                    }
                } catch (const std::exception& request_error) {
                    report_request_error(config, request_error.what());
                }

                accept_next();
            });
    };

    accept_next();
    context.run();
}

}
