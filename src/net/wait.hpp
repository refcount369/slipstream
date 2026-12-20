#pragma once

// poll() on one stream with a deadline, so a client can wait for "data from
// the server" and "next row is due" at the same time on a single thread.

#include <chrono>
#include <expected>

#include "net/tcp.hpp"

namespace slipstream::net {

// true if the stream is readable (data, or the peer closed), false if the
// deadline passed first. A deadline in the past polls without blocking.
// poll() has millisecond resolution: this can return up to 1 ms early, so
// callers re-check their own deadline.
[[nodiscard]] std::expected<bool, NetError> wait_readable(
    const TcpStream& stream, std::chrono::steady_clock::time_point deadline) noexcept;

}  // namespace slipstream::net
