#include "remote_archive/extraction/archive_extractors.hpp"
#include "remote_archive/network/protocol.hpp"
#include "remote_archive/network/remote_archive_input.hpp"

#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <vector>

namespace {

using remote_archive::network::ArchiveRecord;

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

std::vector<ArchiveRecord> fetch_archives(
    const std::string& host,
    const std::string& port) {
    boost::asio::io_context context;
    boost::asio::ip::tcp::resolver resolver(context);
    remote_archive::network::TcpSocket socket(context);
    boost::asio::connect(socket, resolver.resolve(host, port));

    remote_archive::network::write_list_request(socket);
    const auto response = remote_archive::network::read_response(socket);
    if (response.status != remote_archive::network::ResponseStatus::ok) {
        throw std::runtime_error("Server could not provide its archive listing");
    }
    return remote_archive::network::read_archive_listing(socket, response.payload_size);
}

void print_archives(const std::vector<ArchiveRecord>& archives) {
    if (archives.empty()) {
        std::cout << "No supported archives found on the server.\n";
        return;
    }
    for (std::size_t index = 0; index < archives.size(); ++index) {
        std::cout << index + 1 << ") [" << archives[index].format_id << "] "
                  << archives[index].archive_path << '\n';
    }
}

void extract_archive(
    const std::string& host,
    const std::string& port,
    const std::string& format,
    const std::filesystem::path& archive_path,
    const std::filesystem::path& destination) {
    validate_archive_path(archive_path);

    remote_archive::extraction::ExtractorRegistry registry;
    remote_archive::extraction::register_builtin_extractors(registry);
    auto extractor = registry.create(format);

    boost::asio::io_context context;
    boost::asio::ip::tcp::resolver resolver(context);
    remote_archive::network::TcpSocket socket(context);
    boost::asio::connect(socket, resolver.resolve(host, port));
    remote_archive::network::write_request(
        socket,
        {remote_archive::network::RequestOperation::extract_archive,
         format,
         archive_path.generic_string()});

    const auto response = remote_archive::network::read_response(socket);
    if (response.status != remote_archive::network::ResponseStatus::ok) {
        throw std::runtime_error(
            response.status == remote_archive::network::ResponseStatus::invalid_request
                ? "Server rejected the archive request"
                : "Requested archive is unavailable on the server");
    }

    remote_archive::network::RemoteArchiveInput archive_input(
        socket, response.payload_size);
    const auto result = extractor->extract(
        archive_input,
        destination,
        archive_path.filename().string(),
        std::stop_token{});
    if (result.status == remote_archive::extraction::ExtractionStatus::cancelled) {
        std::cout << "Extraction cancelled\n";
        return;
    }
    std::cout << "Extraction completed\n";
}

void select_archive(
    const std::string& host,
    const std::string& port,
    const std::filesystem::path& destination) {
    const auto archives = fetch_archives(host, port);
    print_archives(archives);
    if (archives.empty()) {
        return;
    }

    std::cout << "Select an archive number: " << std::flush;
    std::size_t selection = 0;
    if (!(std::cin >> selection) || selection == 0 || selection > archives.size()) {
        throw std::invalid_argument("Archive selection is invalid");
    }

    const auto& archive = archives[selection - 1];
    extract_archive(
        host, port, archive.format_id, archive.archive_path, destination);
}

void run_client(int argc, char* argv[]) {
    if (argc < 4) {
        throw std::invalid_argument(
            "Usage: remote_archive_client <host> <port> list | "
            "select <destination> | <format> <archive-path> <destination>");
    }

    const std::string host(argv[1]);
    const std::string port(argv[2]);
    const std::string command(argv[3]);

    if (command == "list" && argc == 4) {
        print_archives(fetch_archives(host, port));
        return;
    }
    if (command == "select" && argc == 5) {
        select_archive(host, port, argv[4]);
        return;
    }
    if (argc == 6) {
        extract_archive(host, port, command, argv[4], argv[5]);
        return;
    }
    throw std::invalid_argument(
        "Usage: remote_archive_client <host> <port> list | "
        "select <destination> | <format> <archive-path> <destination>");
}

}

int main(int argc, char* argv[]) {
    try {
        run_client(argc, argv);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Client error: " << error.what() << '\n';
        return 1;
    }
}