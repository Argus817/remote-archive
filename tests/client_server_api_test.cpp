#include "remote_archive/client.hpp"
#include "remote_archive/server.hpp"

#include <archive.h>
#include <archive_entry.h>
#include <boost/asio.hpp>

#include <chrono>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

struct ArchiveDeleter {
    void operator()(archive* value) const noexcept {
        archive_write_free(value);
    }
};

struct EntryDeleter {
    void operator()(archive_entry* value) const noexcept {
        archive_entry_free(value);
    }
};

void require_archive_success(archive* value, int result, const std::string& action) {
    if (result < ARCHIVE_WARN) {
        const char* detail = archive_error_string(value);
        throw std::runtime_error(
            action + (detail == nullptr ? "" : ": " + std::string(detail)));
    }
}

std::uint16_t find_available_port() {
    boost::asio::io_context context;
    boost::asio::ip::tcp::acceptor acceptor(
        context,
        {boost::asio::ip::make_address("127.0.0.1"), 0});
    return acceptor.local_endpoint().port();
}

void create_zip(const std::filesystem::path& path) {
    std::unique_ptr<archive, ArchiveDeleter> writer(archive_write_new());
    if (!writer) {
        throw std::runtime_error("Could not allocate API test archive writer");
    }
    require_archive_success(
        writer.get(), archive_write_set_format_zip(writer.get()),
        "Could not select API test ZIP format");
    const auto filename = path.string();
    require_archive_success(
        writer.get(), archive_write_open_filename(writer.get(), filename.c_str()),
        "Could not open API test ZIP");

    std::unique_ptr<archive_entry, EntryDeleter> entry(archive_entry_new());
    if (!entry) {
        throw std::runtime_error("Could not allocate API test archive entry");
    }
    constexpr std::string_view contents = "api payload";
    archive_entry_set_pathname(entry.get(), "payload.txt");
    archive_entry_set_filetype(entry.get(), AE_IFREG);
    archive_entry_set_perm(entry.get(), 0644);
    archive_entry_set_size(entry.get(), static_cast<la_int64_t>(contents.size()));
    require_archive_success(
        writer.get(), archive_write_header(writer.get(), entry.get()),
        "Could not write API test archive header");
    if (archive_write_data(writer.get(), contents.data(), contents.size()) !=
        static_cast<la_ssize_t>(contents.size())) {
        throw std::runtime_error("Could not write API test archive contents");
    }
    require_archive_success(
        writer.get(), archive_write_finish_entry(writer.get()),
        "Could not finish API test archive entry");
    require_archive_success(
        writer.get(), archive_write_close(writer.get()),
        "Could not close API test archive");
}

}

int main() {
    const auto suffix =
        std::chrono::steady_clock::now().time_since_epoch().count();
    const auto root =
        std::filesystem::current_path() /
        ("remote_archive_api_test_" + std::to_string(suffix));
    const auto archive_name = "listed-" + std::to_string(suffix) + ".zip";
    const auto default_destination =
        std::filesystem::current_path() / std::filesystem::path(archive_name).stem();
    std::filesystem::create_directories(root);

    std::stop_source stop_source;
    std::promise<void> server_started;
    auto server_started_future = server_started.get_future();
    std::exception_ptr server_error;
    std::thread server_thread;

    try {
        create_zip(root / archive_name);
        const auto port = find_available_port();
        bool startup_reported = false;
        remote_archive::server::ServerConfig config{
            root,
            "127.0.0.1",
            port,
            [&](std::string_view message) {
                if (!startup_reported && message.starts_with("Indexed ")) {
                    startup_reported = true;
                    server_started.set_value();
                }
            }};

        server_thread = std::thread([&] {
            try {
                remote_archive::server::run_server(config, stop_source.get_token());
            } catch (...) {
                server_error = std::current_exception();
            }
        });

        if (server_started_future.wait_for(std::chrono::seconds(5)) !=
            std::future_status::ready) {
            throw std::runtime_error("Server library did not start in time");
        }

        const auto archives =
            remote_archive::client::list_archives("127.0.0.1", std::to_string(port));
        if (archives.size() != 1 ||
            archives.front().format_id != "zip" ||
            archives.front().archive_path != archive_name) {
            throw std::runtime_error("Client library received an unexpected listing");
        }

        const auto destination = root / "output";
        remote_archive::client::extract_archive(
            "127.0.0.1", std::to_string(port), "zip", archive_name, destination);
        std::ifstream extracted(destination / "payload.txt", std::ios::binary);
        const std::string extracted_contents{
            std::istreambuf_iterator<char>(extracted),
            std::istreambuf_iterator<char>()};
        if (extracted_contents != "api payload") {
            throw std::runtime_error("Client library did not extract the archive");
        }

        std::uint64_t reported_bytes = 0;
        std::uint64_t reported_total_bytes = 0;
        std::string reported_entry;
        const auto returned_bytes = remote_archive::client::extract_archive(
            "127.0.0.1",
            std::to_string(port),
            "zip",
            archive_name,
            {},
            [&](const remote_archive::extraction::ExtractionProgress& progress) {
                reported_bytes = progress.bytes_extracted;
                reported_total_bytes = progress.total_bytes;
                reported_entry = progress.entry_name;
            });
        std::ifstream default_extracted(
            default_destination / "payload.txt", std::ios::binary);
        const std::string default_contents{
            std::istreambuf_iterator<char>(default_extracted),
            std::istreambuf_iterator<char>()};
        if (default_contents != "api payload" ||
            reported_bytes != std::string_view("api payload").size() ||
            reported_total_bytes != std::string_view("api payload").size() ||
            returned_bytes != std::string_view("api payload").size() ||
            reported_entry != "payload.txt") {
            throw std::runtime_error(
                "Default output directory, byte totals, or extraction progress was incorrect");
        }

        std::filesystem::remove_all(default_destination);
        stop_source.request_stop();
        server_thread.join();
        if (server_error) {
            std::rethrow_exception(server_error);
        }

        bool connection_error_reported = false;
        try {
            (void)remote_archive::client::list_archives("127.0.0.1", "0");
        } catch (const remote_archive::client::ConnectionError& error) {
            connection_error_reported =
                std::string(error.what()).find("offline or unreachable") !=
                std::string::npos;
        }
        if (!connection_error_reported) {
            throw std::runtime_error("Client did not report a server connection failure");
        }

        std::filesystem::remove_all(root);
    } catch (...) {
        stop_source.request_stop();
        if (server_thread.joinable()) {
            server_thread.join();
        }
        std::filesystem::remove_all(default_destination);
        std::filesystem::remove_all(root);
        throw;
    }

    std::cout << "Client/server API test passed\n";
}
