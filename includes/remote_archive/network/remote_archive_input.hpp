#pragma once

#include "remote_archive/extraction/archive_extractor.hpp"
#include "remote_archive/network/protocol.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>

namespace remote_archive::network {

class RemoteArchiveInput final : public extraction::ArchiveInput {
public:
    RemoteArchiveInput(TcpSocket& socket, std::uint64_t archive_size)
        : socket_(socket), archive_size_(archive_size) {}

    std::size_t read(std::span<std::byte> destination) override {
        if (destination.empty() || position_ == archive_size_) {
            return 0;
        }

        const auto count = static_cast<std::uint32_t>(
            std::min<std::uint64_t>(
                {destination.size(), archive_size_ - position_, max_range_length}));
        write_range_request(socket_, position_, count);
        boost::asio::read(socket_, boost::asio::buffer(destination.data(), count));
        position_ += count;
        return count;
    }

    std::uint64_t seek(std::int64_t offset, extraction::SeekOrigin origin) override {
        std::uint64_t base = 0;
        switch (origin) {
        case extraction::SeekOrigin::begin:
            base = 0;
            break;
        case extraction::SeekOrigin::current:
            base = position_;
            break;
        case extraction::SeekOrigin::end:
            base = archive_size_;
            break;
        default:
            throw std::invalid_argument("Invalid archive seek origin");
        }

        std::uint64_t target = base;
        if (offset >= 0) {
            const auto distance = static_cast<std::uint64_t>(offset);
            if (distance > archive_size_ - base) {
                throw std::out_of_range("Archive seek is past the end of the stream");
            }
            target += distance;
        } else {
            const auto distance = static_cast<std::uint64_t>(-(offset + 1)) + 1;
            if (distance > base) {
                throw std::out_of_range("Archive seek is before the start of the stream");
            }
            target -= distance;
        }

        position_ = target;
        return position_;
    }

    [[nodiscard]] std::uint64_t size() const noexcept override {
        return archive_size_;
    }

private:
    TcpSocket& socket_;
    std::uint64_t archive_size_;
    std::uint64_t position_ = 0;
};

}
