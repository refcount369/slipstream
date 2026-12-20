#include "net/tcp.hpp"

#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <memory>
#include <string>
#include <thread>

namespace slipstream::net {

namespace {

#ifdef MSG_NOSIGNAL
constexpr int kSendFlags = MSG_NOSIGNAL;  // Linux: per-call SIGPIPE suppression
#else
constexpr int kSendFlags = 0;  // macOS: SO_NOSIGPIPE is set on the socket instead
#endif

NetError from_errno(int err) noexcept {
  switch (err) {
  case EAGAIN:
#if EWOULDBLOCK != EAGAIN
  case EWOULDBLOCK:
#endif
    return {NetErrorKind::WouldBlock, err};
  case ECONNRESET:
  case EPIPE:
    return {NetErrorKind::Reset, err};
  case ECONNREFUSED:
    return {NetErrorKind::Refused, err};
  default:
    return {NetErrorKind::Other, err};
  }
}

std::expected<void, NetError> set_flag(int fd, int level, int option) noexcept {
  const int one = 1;
  if (::setsockopt(fd, level, option, &one, sizeof(one)) != 0) {
    return std::unexpected{from_errno(errno)};
  }
  return {};
}

// options every connected stream gets, on both the connect and accept side
std::expected<void, NetError> configure_stream(int fd) noexcept {
#ifdef SO_NOSIGPIPE
  if (auto r = set_flag(fd, SOL_SOCKET, SO_NOSIGPIPE); !r) {
    return r;
  }
#endif
  return set_flag(fd, IPPROTO_TCP, TCP_NODELAY);
}

std::expected<void, NetError> make_nonblocking(int fd) noexcept {
  const int flags = ::fcntl(fd, F_GETFL, 0);
  if (flags < 0 || ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
    return std::unexpected{from_errno(errno)};
  }
  return {};
}

struct AddrInfoDeleter {
  void operator()(addrinfo* p) const noexcept { ::freeaddrinfo(p); }
};
using AddrInfoPtr = std::unique_ptr<addrinfo, AddrInfoDeleter>;

std::expected<AddrInfoPtr, NetError> resolve(std::string_view host, std::uint16_t port,
                                             int flags) {
  addrinfo hints{};
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  hints.ai_flags = flags | AI_NUMERICSERV;

  const std::string host_str{host};
  const std::string port_str = std::to_string(port);
  addrinfo* result = nullptr;
  if (const int rc = ::getaddrinfo(host_str.c_str(), port_str.c_str(), &hints, &result); rc != 0) {
    return std::unexpected{NetError{NetErrorKind::Resolve, rc}};
  }
  return AddrInfoPtr{result};
}

}  // namespace

std::string describe(NetError e) {
  std::string out{to_string(e.kind)};
  if (e.kind == NetErrorKind::Resolve) {
    out += ": ";
    out += ::gai_strerror(e.errno_value);
  } else if (e.errno_value != 0) {
    out += ": ";
    out += std::strerror(e.errno_value);
  }
  return out;
}

// ---- TcpStream --------------------------------------------------------------

std::expected<TcpStream, NetError> TcpStream::connect(std::string_view host, std::uint16_t port,
                                                      RetryPolicy policy) {
  auto addrs = resolve(host, port, 0);
  if (!addrs) {
    return std::unexpected{addrs.error()};
  }

  auto delay = policy.initial_delay;
  NetError last{NetErrorKind::Refused, ECONNREFUSED};

  for (int attempt = 0; attempt < policy.max_attempts; ++attempt) {
    // getaddrinfo can return several addresses (e.g. IPv6 and IPv4 for
    // localhost); try each, with a fresh socket per try.
    for (const addrinfo* ai = addrs->get(); ai != nullptr; ai = ai->ai_next) {
      Fd fd{::socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol)};
      if (!fd.valid()) {
        return std::unexpected{from_errno(errno)};
      }
      if (::connect(fd.get(), ai->ai_addr, ai->ai_addrlen) == 0) {
        if (auto r = configure_stream(fd.get()); !r) {
          return std::unexpected{r.error()};
        }
        return TcpStream{std::move(fd)};
      }
      const int err = errno;
      // EINTR during connect leaves the attempt running in the background;
      // the simplest correct handling is to drop this socket and try again.
      if (err != ECONNREFUSED && err != EINTR) {
        return std::unexpected{from_errno(err)};
      }
      last = from_errno(ECONNREFUSED);
    }
    std::this_thread::sleep_for(delay);
    delay = std::min(delay * 2, policy.max_delay);
  }
  return std::unexpected{last};
}

std::expected<std::size_t, NetError> TcpStream::recv_some(std::span<std::byte> buf) noexcept {
  if (buf.empty()) {
    // recv() with length 0 also returns 0, which would look like PeerClosed
    return std::unexpected{NetError{NetErrorKind::Other, ENOBUFS}};
  }
  while (true) {
    const ssize_t n = ::recv(m_fd.get(), buf.data(), buf.size(), 0);
    if (n > 0) {
      return static_cast<std::size_t>(n);
    }
    if (n == 0) {
      return std::unexpected{NetError{NetErrorKind::PeerClosed, 0}};
    }
    if (errno != EINTR) {
      return std::unexpected{from_errno(errno)};
    }
  }
}

std::expected<void, NetError> TcpStream::send_all(std::span<const std::byte> data) noexcept {
  while (!data.empty()) {
    const ssize_t n = ::send(m_fd.get(), data.data(), data.size(), kSendFlags);
    if (n >= 0) {
      data = data.subspan(static_cast<std::size_t>(n));
    } else if (errno != EINTR) {
      return std::unexpected{from_errno(errno)};
    }
  }
  return {};
}

std::expected<std::size_t, NetError> TcpStream::send_some(std::span<const std::byte> data) noexcept {
  while (true) {
    const ssize_t n = ::send(m_fd.get(), data.data(), data.size(), kSendFlags);
    if (n >= 0) {
      return static_cast<std::size_t>(n);
    }
    if (errno != EINTR) {
      return std::unexpected{from_errno(errno)};
    }
  }
}

std::expected<void, NetError> TcpStream::set_nonblocking() noexcept {
  return make_nonblocking(m_fd.get());
}

std::expected<void, NetError> TcpStream::shutdown_write() noexcept {
  if (::shutdown(m_fd.get(), SHUT_WR) != 0) {
    if (errno == ENOTCONN) {
      return std::unexpected{NetError{NetErrorKind::PeerClosed, ENOTCONN}};
    }
    return std::unexpected{from_errno(errno)};
  }
  return {};
}

// ---- TcpListener ------------------------------------------------------------

std::expected<TcpListener, NetError> TcpListener::bind(std::string_view host, std::uint16_t port) {
  auto addrs = resolve(host, port, AI_PASSIVE);
  if (!addrs) {
    return std::unexpected{addrs.error()};
  }

  NetError last{};
  for (const addrinfo* ai = addrs->get(); ai != nullptr; ai = ai->ai_next) {
    Fd fd{::socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol)};
    if (!fd.valid()) {
      last = from_errno(errno);
      continue;
    }
    if (auto r = set_flag(fd.get(), SOL_SOCKET, SO_REUSEADDR); !r) {
      return std::unexpected{r.error()};
    }
    if (::bind(fd.get(), ai->ai_addr, ai->ai_addrlen) != 0 || ::listen(fd.get(), 16) != 0) {
      last = from_errno(errno);
      continue;
    }

    // read back the port, which matters when the caller asked for port 0
    sockaddr_storage bound{};
    socklen_t len = sizeof(bound);
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): the sockets API takes sockaddr*
    if (::getsockname(fd.get(), reinterpret_cast<sockaddr*>(&bound), &len) != 0) {
      return std::unexpected{from_errno(errno)};
    }
    std::uint16_t bound_port = 0;
    if (bound.ss_family == AF_INET) {
      sockaddr_in in4{};
      std::memcpy(&in4, &bound, sizeof(in4));
      bound_port = ntohs(in4.sin_port);
    } else {
      sockaddr_in6 in6{};
      std::memcpy(&in6, &bound, sizeof(in6));
      bound_port = ntohs(in6.sin6_port);
    }
    return TcpListener{std::move(fd), bound_port};
  }
  return std::unexpected{last};
}

std::expected<void, NetError> TcpListener::set_nonblocking() noexcept {
  return make_nonblocking(m_fd.get());
}

std::expected<TcpStream, NetError> TcpListener::accept() noexcept {
  while (true) {
    Fd fd{::accept(m_fd.get(), nullptr, nullptr)};
    if (fd.valid()) {
      if (auto r = configure_stream(fd.get()); !r) {
        return std::unexpected{r.error()};
      }
      return TcpStream{std::move(fd)};
    }
    // ECONNABORTED: a client reset while still queued; wait for the next one
    if (errno != EINTR && errno != ECONNABORTED) {
      return std::unexpected{from_errno(errno)};
    }
  }
}

}  // namespace slipstream::net
