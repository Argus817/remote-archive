#include "remote_archive/client.hpp"

#include "remote_archive/extraction/archive_extractors.hpp"
#include "remote_archive/network/protocol.hpp"
#include "remote_archive/network/remote_archive_input.hpp"

#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>

namespace remote_archive::client {
namespace {

void validate_archive_path(const std::filesystem::path& archive_path) {
    if (archive_path.empty() || archive_path.is_absolute()) {
        throw std::invalid_argument("Archive path must be relative to the server root");
    }
    for (const auto& component : archive_path) {
        if (component == "." || component == "..") {
            throw std::invalid_argument("Archive path cannot contain traversal components");
        }
    }
}

network::TcpSocket connect_to_server(
    boost::asio::io_context& context,
    const std::string& host,
    const std::string& port) {
    boost::asio::ip::tcp::resolver resolver(context);
    network::TcpSocket socket(context);
    boost::asio::connect(socket, resolver.resolve(host, port));
    return socket;
}

}

std::vector<catalog::ArchiveRecord> list_archives(
    const std::string& host,
    const std::string& port) {
    boost::asio::io_context context;
    auto socket = connect_to_server(context, host, port);

    network::write_list_request(socket);
    const auto response = network::read_response(socket);
    if (response.status != network::ResponseStatus::ok) {
        throw std::runtime_error("Server could not provide its archive listing");
    }
    return network::read_archive_listing(socket, response.payload_size);
}

void extract_archive(
    const std::string& host,
    const std::string& port,
    const std::string& format,
    const std::filesystem::path& archive_path,
    const std::filesystem::path& destination) {
    validate_archive_path(archive_path);

    extraction::ExtractorRegistry registry;
    extraction::register_builtin_extractors(registry);
    auto extractor = registry.create(format);

    boost::asio::io_context context;
    auto socket = connect_to_server(context, host, port);
    network::write_request(
        socket,
        {network::RequestOperation::extract_archive,
         format,
         archive_path.generic_string()});

    const auto response = network::read_response(socket);
    if (response.status != network::ResponseStatus::ok) {
        throw std::runtime_error(
            response.status == network::ResponseStatus::invalid_request
                ? "Server rejected the archive request"
                : "Requested archive is unavailable on the server");
    }

    network::RemoteArchiveInput archive_input(socket, response.payload_size);
    const auto result = extractor->extract(
        archive_input,
        destination,
        archive_path.filename().string(),
        {});
    if (result.status == extraction::ExtractionStatus::cancelled) {
        throw std::runtime_error("Extraction was cancelled");
    }
}

}
