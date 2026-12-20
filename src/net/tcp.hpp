#pragma once

// Blocking TCP built on POSIX sockets. Callers deal in streams and NetError,
// not file descriptors, errno and sockaddrs.
//
// - EINTR is retried internally and never reaches the caller.
// - Every stream has TCP_NODELAY set: small frames go out immediately instead
//   of waiting for Nagle's algorithm to batch them.
// - Writing to a closed peer returns NetErrorKind::Reset instead of raising
//   SIGPIPE (MSG_NOSIGNAL on Linux, SO_NOSIGPIPE on macOS).

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>
#include <utility>

#include "net/fd.hpp"
#include "net/net_error.hpp"

namespace slipstream::net {

// connect() retries only "connection refused" (server not listening yet),
// with exponential backoff. Any other failure returns immediately.
struct RetryPolicy {
  int max_attempts = 50;
  std::chrono::milliseconds initial_delay{20};
  std::chrono::milliseconds max_delay{500};
};

class TcpStream {
public:
  TcpStream(TcpStream&&) noexcept = default;
  TcpStream& operator=(TcpStream&&) noexcept = default;
  TcpStream(const TcpStream&) = delete;
  TcpStream& operator=(const TcpStream&) = delete;
  ~TcpStream() = default;

  // host: name ("localhost") or numeric address ("127.0.0.1"); port in host byte order
  [[nodiscard]] static std::expected<TcpStream, NetError> connect(std::string_view host,
                                                                  std::uint16_t port,
                                                                  RetryPolicy policy = {});

  // Reads 1..buf.size() bytes, blocking until at least one arrives.
  // PeerClosed on orderly shutdown (recv() == 0). buf must not be empty.
  [[nodiscard]] std::expected<std::size_t, NetError> recv_some(std::span<std::byte> buf) noexcept;

  // Sends every byte, looping over partial writes. Blocking sockets only.
  [[nodiscard]] std::expected<void, NetError> send_all(std::span<const std::byte> data) noexcept;

  // Sends what the kernel will take right now: 1..data.size() bytes, or
  // WouldBlock on a non-blocking socket whose send buffer is full.
  [[nodiscard]] std::expected<std::size_t, NetError> send_some(
      std::span<const std::byte> data) noexcept;

  // Non-blocking: recv_some / send_some return WouldBlock instead of waiting.
  // For event loops, where only epoll_wait() may block.
  [[nodiscard]] std::expected<void, NetError> set_nonblocking() noexcept;

  // Half-close: sends FIN so the peer reads PeerClosed, but this side can
  // keep receiving whatever the peer still sends.
  [[nodiscard]] std::expected<void, NetError> shutdown_write() noexcept;

  [[nodiscard]] int native_handle() const noexcept { return m_fd.get(); }

private:
  friend class TcpListener;
  explicit TcpStream(Fd fd) noexcept : m_fd(std::move(fd)) {}

  Fd m_fd;
};

class TcpListener {
public:
  TcpListener(TcpListener&&) noexcept = default;
  TcpListener& operator=(TcpListener&&) noexcept = default;
  TcpListener(const TcpListener&) = delete;
  TcpListener& operator=(const TcpListener&) = delete;
  ~TcpListener() = default;

  // Binds and listens, with SO_REUSEADDR so a restarted server can rebind
  // while old connections sit in TIME_WAIT. Port 0 lets the OS pick; read it
  // back with port().
  [[nodiscard]] static std::expected<TcpListener, NetError> bind(std::string_view host,
                                                                 std::uint16_t port);

  // Blocks until a client connects; on a non-blocking listener, returns
  // WouldBlock when no client is waiting.
  [[nodiscard]] std::expected<TcpStream, NetError> accept() noexcept;

  [[nodiscard]] std::expected<void, NetError> set_nonblocking() noexcept;

  [[nodiscard]] std::uint16_t port() const noexcept { return m_port; }
  [[nodiscard]] int native_handle() const noexcept { return m_fd.get(); }

private:
  TcpListener(Fd fd, std::uint16_t port) noexcept : m_fd(std::move(fd)), m_port(port) {}

  Fd m_fd;
  std::uint16_t m_port = 0;
};

}  // namespace slipstream::net
