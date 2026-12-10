#include "remote_archive/client.hpp"

#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void print_archives(
    const std::vector<remote_archive::catalog::ArchiveRecord>& archives) {
    if (archives.empty()) {
        std::cout << "No supported archives found on the server.\n";
        return;
    }
    for (std::size_t index = 0; index < archives.size(); ++index) {
        std::cout << index + 1 << ") [" << archives[index].format_id << "] "
                  << archives[index].archive_path << '\n';
    }
}

void extract_and_report(
    const std::string& host,
    const std::string& port,
    const std::string& format,
    const std::filesystem::path& archive_path,
    const std::filesystem::path& destination) {
    remote_archive::client::extract_archive(
        host,
        port,
        format,
        archive_path,
        destination,
        [](const remote_archive::extraction::ExtractionProgress& progress) {
            std::cout << "\rExtracted " << progress.bytes_extracted << " / "
                      << progress.total_bytes << " bytes - "
                      << progress.entry_name << std::flush;
        });
    std::cout << "\nExtraction completed\n";
}

void select_archive(
    const std::string& host,
    const std::string& port,
    const std::filesystem::path& destination) {
    const auto archives = remote_archive::client::list_archives(host, port);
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
    extract_and_report(
        host, port, archive.format_id, archive.archive_path, destination);
}

void run_client(int argc, char* argv[]) {
    if (argc < 4) {
        throw std::invalid_argument(
            "Usage: remote_archive_client <host> <port> list | "
            "select [destination] | <format> <archive-path> [destination]");
    }

    const std::string host(argv[1]);
    const std::string port(argv[2]);
    const std::string command(argv[3]);

    if (command == "list" && argc == 4) {
        print_archives(remote_archive::client::list_archives(host, port));
        return;
    }
    if (command == "select" && (argc == 4 || argc == 5)) {
        select_archive(host, port, argc == 5 ? argv[4] : std::filesystem::path{});
        return;
    }
    if (argc == 5 || argc == 6) {
        extract_and_report(
            host,
            port,
            command,
            argv[4],
            argc == 6 ? std::filesystem::path(argv[5]) : std::filesystem::path{});
        return;
    }
    throw std::invalid_argument(
        "Usage: remote_archive_client <host> <port> list | "
        "select [destination] | <format> <archive-path> [destination]");
}

}

int main(int argc, char* argv[]) {
    try {
        run_client(argc, argv);
        return 0;
    } catch (const remote_archive::client::ConnectionError& error) {
        std::cerr << "Connection error: " << error.what() << '\n';
        return 1;
    } catch (const std::exception& error) {
        std::cerr << "Client error: " << error.what() << '\n';
        return 1;
    }
}