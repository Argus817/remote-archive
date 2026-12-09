#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <stop_token>
#include <string>
#include <string_view>

namespace remote_archive::server {

struct ServerConfig {
    std::filesystem::path archive_root;
    std::string listen_address = "127.0.0.1";
    std::uint16_t port = 9000;
    std::function<void(std::string_view)> on_log;
};

// Blocks until the stop token is requested; an active request completes first.
void run_server(
    const ServerConfig& config,
    std::stop_token stop_token = {});

}
