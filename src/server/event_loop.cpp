#include "server/event_loop.hpp"

#include <cerrno>

namespace slipstream::server {

namespace {

std::uint32_t interest(bool want_write, bool want_read = true) noexcept {
  // EPOLLRDHUP: also wake when the peer half-closes. It is paused along with
  // EPOLLIN, or a paused client that hangs up would wake the loop non-stop.
  return (want_read ? EPOLLIN | EPOLLRDHUP : 0U) | (want_write ? EPOLLOUT : 0U);
}

net::NetError last_error() noexcept { return {net::NetErrorKind::Other, errno}; }

}  // namespace

std::expected<EventLoop, net::NetError> EventLoop::create() noexcept {
  net::Fd fd{::epoll_create1(EPOLL_CLOEXEC)};
  if (!fd.valid()) {
    return std::unexpected{last_error()};
  }
  return EventLoop{std::move(fd)};
}

std::expected<void, net::NetError> EventLoop::add(int fd, std::uint64_t token,
                                                  bool want_write) noexcept {
  epoll_event ev{};
  ev.events = interest(want_write);
  ev.data.u64 = token;
  if (::epoll_ctl(m_epfd.get(), EPOLL_CTL_ADD, fd, &ev) != 0) {
    return std::unexpected{last_error()};
  }
  return {};
}

std::expected<void, net::NetError> EventLoop::modify(int fd, std::uint64_t token,
                                                     bool want_write, bool want_read) noexcept {
  epoll_event ev{};
  ev.events = interest(want_write, want_read);
  ev.data.u64 = token;
  if (::epoll_ctl(m_epfd.get(), EPOLL_CTL_MOD, fd, &ev) != 0) {
    return std::unexpected{last_error()};
  }
  return {};
}

void EventLoop::remove(int fd) noexcept {
  // failure only means fd wasn't registered; nothing to undo
  (void)::epoll_ctl(m_epfd.get(), EPOLL_CTL_DEL, fd, nullptr);
}

std::expected<std::span<const EventLoop::Ready>, net::NetError> EventLoop::wait(
    int timeout_ms) noexcept {
  while (true) {
    const int n = ::epoll_wait(m_epfd.get(), m_raw.data(), static_cast<int>(kMaxEvents), timeout_ms);
    if (n >= 0) {
      const auto count = static_cast<std::size_t>(n);
      for (std::size_t i = 0; i < count; ++i) {
        const std::uint32_t ev = m_raw[i].events;
        m_ready[i] = Ready{
            .token = m_raw[i].data.u64,
            .readable = (ev & (EPOLLIN | EPOLLRDHUP | EPOLLHUP | EPOLLERR)) != 0,
            .writable = (ev & EPOLLOUT) != 0,
        };
      }
      return std::span<const Ready>{m_ready.data(), count};
    }
    if (errno != EINTR) {
      return std::unexpected{last_error()};
    }
  }
}

}  // namespace slipstream::server
