#include "remote_archive/server.hpp"

#include <charconv>
#include <cstdint>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>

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

}

int main(int argc, char* argv[]) {
    if (argc != 4) {
        std::cerr << "Usage: remote_archive_server <archive-root> <listen-address> <port>\n";
        return 2;
    }

    try {
        remote_archive::server::run_server({
            argv[1],
            argv[2],
            parse_port(argv[3]),
            [](std::string_view message) {
                std::cout << message << '\n';
            }});
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Server error: " << error.what() << '\n';
        return 1;
    }
}
