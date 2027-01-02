#pragma once

// Level-triggered epoll (Linux only). One thread sleeps in wait() until a
// descriptor is ready; nothing spins.
//
// Level-triggered: a descriptor keeps being reported while it's still readable,
// so handling one recv() per wake-up is correct. Edge-triggered would report it
// once and require reading until EAGAIN, a classic source of lost events.
// (Comparing the two is in docs/performance-backlog.md.)

#include <sys/epoll.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>

#include "net/fd.hpp"
#include "net/net_error.hpp"

namespace slipstream::server {

class EventLoop {
public:
  struct Ready {
    std::uint64_t token = 0;
    bool readable = false;  // includes hang-up and error: the next recv() says which
    bool writable = false;
  };

  [[nodiscard]] static std::expected<EventLoop, net::NetError> create() noexcept;

  // token is returned with every readiness report for fd
  [[nodiscard]] std::expected<void, net::NetError> add(int fd, std::uint64_t token,
                                                       bool want_write = false) noexcept;
  // want_read = false pauses reading: unread data waits in the kernel's buffer
  [[nodiscard]] std::expected<void, net::NetError> modify(int fd, std::uint64_t token,
                                                          bool want_write,
                                                          bool want_read = true) noexcept;
  void remove(int fd) noexcept;

  // Blocks until something is ready or timeout_ms passes (-1 = no timeout).
  // The returned span is valid until the next wait().
  [[nodiscard]] std::expected<std::span<const Ready>, net::NetError> wait(int timeout_ms) noexcept;

private:
  explicit EventLoop(net::Fd fd) noexcept : m_epfd(std::move(fd)) {}

  static constexpr std::size_t kMaxEvents = 16;
  net::Fd m_epfd;
  std::array<epoll_event, kMaxEvents> m_raw{};
  std::array<Ready, kMaxEvents> m_ready{};
};

}  // namespace slipstream::server
