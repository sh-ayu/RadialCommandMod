// Reading the game's objects without trusting them. Host tested (libc++'s std::string layout is spelled out here,
// because the host compiler's std::string differs).
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

namespace radial::android {

template <class T>
T& field(void* object, std::size_t offset) noexcept {
    return *reinterpret_cast<T*>(static_cast<std::byte*>(object) + offset);
}

// A user-space, pointer-aligned address. The top byte may carry a tag on arm64.
inline bool plausible(void const* p) noexcept {
    auto const a = reinterpret_cast<std::uintptr_t>(p) & 0x00FFFFFFFFFFFFFFull;
    return a >= 0x10000 && a < 0x0001000000000000ull && a % alignof(void*) == 0;
}

// Copies a libc++ std::string (24 bytes: capacity|1, size, data; or size*2 and up to 22 characters inline).
// False when it does not look like one.
inline bool readString(void const* at, std::string& out, std::size_t maxBytes = 1024) {
    out.clear();
    if (!plausible(at)) return false;
    auto const*   bytes = static_cast<unsigned char const*>(at);
    if ((bytes[0] & 1u) == 0) {
        std::size_t const size = bytes[0] >> 1;
        if (size > 22) return false;
        out.assign(reinterpret_cast<char const*>(bytes) + 1, size);
        return true;
    }
    std::uint64_t capacity, size;
    char const*   data;
    std::memcpy(&capacity, bytes, 8);
    std::memcpy(&size, bytes + 8, 8);
    std::memcpy(&data, bytes + 16, 8);
    capacity &= ~std::uint64_t{1};
    if (size >= capacity || size > maxBytes || !plausible(data)) return false;
    out.assign(data, static_cast<std::size_t>(size));
    return true;
}

// Social::GameConnectionInfo on 1.26.71.1 arm64, read from its copy constructor (0x8ed7850).
namespace connection {
inline constexpr std::size_t kInClient = 0x6F8; // ClientInstance: std::optional<GameConnectionInfo>
inline constexpr std::size_t kEngaged  = 0x280; // the optional's flag
inline constexpr std::size_t kType     = 0x00;  // Social::ConnectionType (short): -1 undefined, 0 local
inline constexpr std::size_t kHostIp   = 0x20;
inline constexpr std::size_t kUrl      = 0x38;
inline constexpr std::size_t kName     = 0x68;
inline constexpr std::size_t kPort     = 0x84;
} // namespace connection

struct ConnectionInfo {
    int         type = -1;
    std::string hostIp, url, serverName;
    int         port = 0;
};

// `info` points at the std::optional. False when it is empty or not what we expect.
inline bool readConnection(void* info, ConnectionInfo& out) {
    out = {};
    if (!plausible(info) || field<std::uint8_t>(info, connection::kEngaged) != 1) return false;
    ConnectionInfo r;
    r.type = field<std::int16_t>(info, connection::kType);
    r.port = field<std::int32_t>(info, connection::kPort);
    if (r.type < -1 || r.type > 32) return false;
    auto const at = [&](std::size_t offset) { return static_cast<std::byte*>(info) + offset; };
    if (!readString(at(connection::kHostIp), r.hostIp) || !readString(at(connection::kUrl), r.url)
        || !readString(at(connection::kName), r.serverName)) {
        return false;
    }
    if (r.port < 0 || r.port > 65535) r.port = 0;
    out = std::move(r);
    return true;
}

} // namespace radial::android
