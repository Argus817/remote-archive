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
    remote_archive::client::extract_archive(
        host, port, archive.format_id, archive.archive_path, destination);
    std::cout << "Extraction completed\n";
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
        print_archives(remote_archive::client::list_archives(host, port));
        return;
    }
    if (command == "select" && argc == 5) {
        select_archive(host, port, argv[4]);
        return;
    }
    if (argc == 6) {
        remote_archive::client::extract_archive(host, port, command, argv[4], argv[5]);
        std::cout << "Extraction completed\n";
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