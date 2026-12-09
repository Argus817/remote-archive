#pragma once

#include "remote_archive/archive_catalog.hpp"

#include <boost/asio.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace remote_archive::network {

using TcpSocket = boost::asio::ip::tcp::socket;

inline constexpr std::size_t max_format_id_length = 32;
inline constexpr std::size_t max_archive_path_length = 4096;
inline constexpr std::size_t max_range_length = 64 * 1024;
inline constexpr std::size_t max_archive_listing_size = 16 * 1024 * 1024;
inline constexpr std::uint32_t max_archive_count = 100000;
inline constexpr std::uint8_t protocol_version = 2;

enum class ResponseStatus : std::uint8_t {
    ok = 0,
    invalid_request = 1,
    unavailable = 2
};

enum class RequestOperation : std::uint8_t {
    list_archives = 1,
    extract_archive = 2
};

struct ArchiveRequest {
    RequestOperation operation;
    std::string format_id;
    std::string archive_path;
};

struct ArchiveResponse {
    ResponseStatus status;
    std::uint64_t payload_size;
};

using ArchiveRecord = catalog::ArchiveRecord;

struct ArchiveRange {
    std::uint64_t offset;
    std::uint32_t length;
};

inline std::uint16_t decode_u16(const std::array<std::uint8_t, 2>& bytes) {
    return static_cast<std::uint16_t>(
        (static_cast<std::uint16_t>(bytes[0]) << 8) |
        static_cast<std::uint16_t>(bytes[1]));
}

inline std::uint64_t decode_u64(const std::array<std::uint8_t, 8>& bytes) {
    std::uint64_t value = 0;
    for (const auto byte : bytes) {
        value = (value << 8) | byte;
    }
    return value;
}

inline std::array<std::uint8_t, 8> encode_u64(std::uint64_t value) {
    std::array<std::uint8_t, 8> bytes{};
    for (std::size_t index = bytes.size(); index > 0; --index) {
        bytes[index - 1] = static_cast<std::uint8_t>(value & 0xff);
        value >>= 8;
    }
    return bytes;
}

inline void write_request_header(
    TcpSocket& socket,
    RequestOperation operation,
    std::uint8_t format_length,
    std::uint16_t path_length) {
    const std::array<std::uint8_t, 9> header{
        'R', 'A', 'R', 'C', protocol_version,
        static_cast<std::uint8_t>(operation),
        format_length,
        static_cast<std::uint8_t>((path_length >> 8) & 0xff),
        static_cast<std::uint8_t>(path_length & 0xff)};
    boost::asio::write(socket, boost::asio::buffer(header));
}

inline void write_list_request(TcpSocket& socket) {
    write_request_header(socket, RequestOperation::list_archives, 0, 0);
}

inline void write_request(TcpSocket& socket, const ArchiveRequest& request) {
    if (request.operation != RequestOperation::extract_archive ||
        request.format_id.empty() ||
        request.format_id.size() > max_format_id_length ||
        request.archive_path.empty() ||
        request.archive_path.size() > max_archive_path_length) {
        throw std::invalid_argument("Request format or archive path has an invalid length");
    }

    write_request_header(
        socket,
        request.operation,
        static_cast<std::uint8_t>(request.format_id.size()),
        static_cast<std::uint16_t>(request.archive_path.size()));
    boost::asio::write(socket, boost::asio::buffer(request.format_id));
    boost::asio::write(socket, boost::asio::buffer(request.archive_path));
}

inline ArchiveRequest read_request(TcpSocket& socket) {
    std::array<std::uint8_t, 9> header{};
    boost::asio::read(socket, boost::asio::buffer(header));
    if (header[0] != 'R' || header[1] != 'A' ||
        header[2] != 'R' || header[3] != 'C' ||
        header[4] != protocol_version ||
        (header[5] != static_cast<std::uint8_t>(RequestOperation::list_archives) &&
         header[5] != static_cast<std::uint8_t>(RequestOperation::extract_archive))) {
        throw std::invalid_argument("Invalid archive request header");
    }

    const auto operation = static_cast<RequestOperation>(header[5]);
    const auto format_length = static_cast<std::size_t>(header[6]);
    const std::array<std::uint8_t, 2> path_length_bytes{header[7], header[8]};
    const auto path_length = static_cast<std::size_t>(decode_u16(path_length_bytes));
    if (operation == RequestOperation::list_archives) {
        if (format_length != 0 || path_length != 0) {
            throw std::invalid_argument("List request must not include archive fields");
        }
        return {operation, {}, {}};
    }
    if (format_length == 0 || format_length > max_format_id_length ||
        path_length == 0 || path_length > max_archive_path_length) {
        throw std::invalid_argument("Invalid archive request lengths");
    }

    std::vector<char> payload(format_length + path_length);
    boost::asio::read(socket, boost::asio::buffer(payload));
    return {
        operation,
        std::string(payload.data(), format_length),
        std::string(payload.data() + format_length, path_length)};
}

inline void write_response(
    TcpSocket& socket,
    ResponseStatus status,
    std::uint64_t payload_size) {
    const auto encoded_size = encode_u64(payload_size);
    std::array<std::uint8_t, 9> header{};
    header[0] = static_cast<std::uint8_t>(status);
    std::copy(encoded_size.begin(), encoded_size.end(), header.begin() + 1);
    boost::asio::write(socket, boost::asio::buffer(header));
}

inline ArchiveResponse read_response(TcpSocket& socket) {
    std::array<std::uint8_t, 9> header{};
    boost::asio::read(socket, boost::asio::buffer(header));
    if (header[0] > static_cast<std::uint8_t>(ResponseStatus::unavailable)) {
        throw std::runtime_error("Server returned an invalid response status");
    }
    std::array<std::uint8_t, 8> encoded_size{};
    std::copy(header.begin() + 1, header.end(), encoded_size.begin());
    return {
        static_cast<ResponseStatus>(header[0]),
        decode_u64(encoded_size)};
}

inline std::vector<std::uint8_t> encode_archive_listing(
    const std::vector<ArchiveRecord>& archives) {
    if (archives.size() > max_archive_count) {
        throw std::length_error("Archive listing contains too many entries");
    }

    std::vector<std::uint8_t> payload{
        static_cast<std::uint8_t>((archives.size() >> 24) & 0xff),
        static_cast<std::uint8_t>((archives.size() >> 16) & 0xff),
        static_cast<std::uint8_t>((archives.size() >> 8) & 0xff),
        static_cast<std::uint8_t>(archives.size() & 0xff)};
    for (const auto& archive : archives) {
        if (archive.format_id.empty() ||
            archive.format_id.size() > max_format_id_length ||
            archive.archive_path.empty() ||
            archive.archive_path.size() > max_archive_path_length) {
            throw std::invalid_argument("Archive listing contains an invalid entry");
        }
        if (payload.size() + 3 + archive.format_id.size() +
                archive.archive_path.size() >
            max_archive_listing_size) {
            throw std::length_error("Archive listing is too large");
        }

        payload.push_back(static_cast<std::uint8_t>(archive.format_id.size()));
        payload.push_back(
            static_cast<std::uint8_t>((archive.archive_path.size() >> 8) & 0xff));
        payload.push_back(static_cast<std::uint8_t>(archive.archive_path.size() & 0xff));
        payload.insert(payload.end(), archive.format_id.begin(), archive.format_id.end());
        payload.insert(payload.end(), archive.archive_path.begin(), archive.archive_path.end());
    }
    return payload;
}

inline std::vector<ArchiveRecord> decode_archive_listing(
    std::span<const std::uint8_t> payload) {
    if (payload.size() < 4 || payload.size() > max_archive_listing_size) {
        throw std::runtime_error("Server returned an invalid archive listing size");
    }

    const auto count =
        (static_cast<std::uint32_t>(payload[0]) << 24) |
        (static_cast<std::uint32_t>(payload[1]) << 16) |
        (static_cast<std::uint32_t>(payload[2]) << 8) |
        static_cast<std::uint32_t>(payload[3]);
    if (count > max_archive_count) {
        throw std::runtime_error("Server returned too many archive entries");
    }

    std::vector<ArchiveRecord> archives;
    archives.reserve(count);
    std::size_t offset = 4;
    for (std::uint32_t index = 0; index < count; ++index) {
        if (payload.size() - offset < 3) {
            throw std::runtime_error("Server returned a truncated archive listing");
        }
        const auto format_length = static_cast<std::size_t>(payload[offset]);
        const std::array<std::uint8_t, 2> path_length_bytes{
            payload[offset + 1], payload[offset + 2]};
        const auto path_length = static_cast<std::size_t>(decode_u16(path_length_bytes));
        offset += 3;
        if (format_length == 0 || format_length > max_format_id_length ||
            path_length == 0 || path_length > max_archive_path_length ||
            payload.size() - offset < format_length + path_length) {
            throw std::runtime_error("Server returned an invalid archive listing entry");
        }

        archives.push_back({
            std::string(
                payload.begin() + static_cast<std::ptrdiff_t>(offset),
                payload.begin() + static_cast<std::ptrdiff_t>(offset + format_length)),
            std::string(
                payload.begin() + static_cast<std::ptrdiff_t>(offset + format_length),
                payload.begin() + static_cast<std::ptrdiff_t>(
                                      offset + format_length + path_length))});
        offset += format_length + path_length;
    }
    if (offset != payload.size()) {
        throw std::runtime_error("Server returned trailing archive listing data");
    }
    return archives;
}

inline std::vector<ArchiveRecord> read_archive_listing(
    TcpSocket& socket,
    std::uint64_t payload_size) {
    if (payload_size < 4 || payload_size > max_archive_listing_size) {
        throw std::runtime_error("Server returned an invalid archive listing size");
    }

    std::vector<std::uint8_t> payload(static_cast<std::size_t>(payload_size));
    boost::asio::read(socket, boost::asio::buffer(payload));
    return decode_archive_listing(payload);
}

inline void write_range_request(
    TcpSocket& socket,
    std::uint64_t offset,
    std::uint32_t length) {
    if (length == 0 || length > max_range_length) {
        throw std::invalid_argument("Archive range length is invalid");
    }

    const auto encoded_offset = encode_u64(offset);
    std::array<std::uint8_t, 16> request{
        'R', 'N', 'G', '1',
        encoded_offset[0], encoded_offset[1], encoded_offset[2], encoded_offset[3],
        encoded_offset[4], encoded_offset[5], encoded_offset[6], encoded_offset[7],
        static_cast<std::uint8_t>((length >> 24) & 0xff),
        static_cast<std::uint8_t>((length >> 16) & 0xff),
        static_cast<std::uint8_t>((length >> 8) & 0xff),
        static_cast<std::uint8_t>(length & 0xff)};
    boost::asio::write(socket, boost::asio::buffer(request));
}

inline ArchiveRange read_range_request(TcpSocket& socket) {
    std::array<std::uint8_t, 16> request{};
    boost::asio::read(socket, boost::asio::buffer(request));
    if (request[0] != 'R' || request[1] != 'N' ||
        request[2] != 'G' || request[3] != '1') {
        throw std::invalid_argument("Invalid archive range request");
    }

    std::array<std::uint8_t, 8> encoded_offset{};
    std::copy(request.begin() + 4, request.begin() + 12, encoded_offset.begin());
    const auto length =
        (static_cast<std::uint32_t>(request[12]) << 24) |
        (static_cast<std::uint32_t>(request[13]) << 16) |
        (static_cast<std::uint32_t>(request[14]) << 8) |
        static_cast<std::uint32_t>(request[15]);
    if (length == 0 || length > max_range_length) {
        throw std::invalid_argument("Archive range length is invalid");
    }
    return {decode_u64(encoded_offset), length};
}

}
