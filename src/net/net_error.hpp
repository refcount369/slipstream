#pragma once

// Socket errors as values. kind is what callers branch on; errno_value keeps
// the detail for logs (for Resolve it holds the getaddrinfo() code instead).

#include <cstdint>
#include <string>
#include <string_view>

namespace slipstream::net {

enum class NetErrorKind : std::uint8_t {
  WouldBlock,  // non-blocking socket has nothing to read / no room to write right now
  PeerClosed,  // orderly shutdown by the peer: recv() returned 0
  Reset,       // connection reset or broken pipe
  Refused,     // nothing listening (after all connect retries)
  Resolve,     // getaddrinfo() failed
  Other,
};

struct NetError {
  NetErrorKind kind = NetErrorKind::Other;
  int errno_value = 0;
};

[[nodiscard]] constexpr std::string_view to_string(NetErrorKind k) noexcept {
  switch (k) {
  case NetErrorKind::WouldBlock:
    return "would block";
  case NetErrorKind::PeerClosed:
    return "peer closed the connection";
  case NetErrorKind::Reset:
    return "connection reset";
  case NetErrorKind::Refused:
    return "connection refused";
  case NetErrorKind::Resolve:
    return "could not resolve host";
  case NetErrorKind::Other:
    return "socket error";
  }
  return "unknown socket error";
}

// human-readable, with the OS message; allocates, so keep it off the hot path
[[nodiscard]] std::string describe(NetError e);

}  // namespace slipstream::net
