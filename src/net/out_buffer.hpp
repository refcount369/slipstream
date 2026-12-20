#pragma once

// Fixed-size outgoing buffer for a non-blocking socket.
//
// In a single-threaded event loop, a blocking send() to a client that stops
// reading would freeze everything once the kernel's send buffer fills. Instead,
// messages are queued here and flushed whenever the socket is writable. If the
// buffer itself fills, the client is too slow: the caller drops it (fail
// closed) rather than growing without limit.

#include <array>
#include <cstddef>
#include <cstring>
#include <expected>
#include <span>

#include "codec/codec.hpp"
#include "net/tcp.hpp"

namespace slipstream::net {

template <std::size_t Capacity>
class OutBuffer {
public:
  // false if there's no room even after compacting: the peer isn't keeping up
  [[nodiscard]] bool append(std::span<const std::byte> bytes) noexcept {
    if (bytes.size() > Capacity - size()) {
      return false;
    }
    if (bytes.size() > Capacity - m_end) {
      compact();
    }
    std::memcpy(m_buf.data() + m_end, bytes.data(), bytes.size());
    m_end += bytes.size();
    return true;
  }

  template <codec::WireMessage M>
  [[nodiscard]] bool append_message(const M& msg) noexcept {
    std::array<std::byte, codec::kFrameSize<M>> frame{};
    (void)codec::encode(msg, frame);  // can't fail: the buffer is exactly one frame
    return append(frame);
  }

  // Sends as much as the socket takes. Success means either everything went
  // or the socket would block (check empty() to tell which).
  [[nodiscard]] std::expected<void, NetError> flush(TcpStream& stream) noexcept {
    while (!empty()) {
      auto n = stream.send_some(std::span<const std::byte>{m_buf}.subspan(m_begin, size()));
      if (!n) {
        if (n.error().kind == NetErrorKind::WouldBlock) {
          return {};
        }
        return std::unexpected{n.error()};
      }
      m_begin += *n;
    }
    m_begin = 0;
    m_end = 0;
    return {};
  }

  [[nodiscard]] bool empty() const noexcept { return m_begin == m_end; }
  [[nodiscard]] std::size_t size() const noexcept { return m_end - m_begin; }

private:
  void compact() noexcept {
    const std::size_t n = size();
    std::memmove(m_buf.data(), m_buf.data() + m_begin, n);
    m_begin = 0;
    m_end = n;
  }

  std::array<std::byte, Capacity> m_buf{};
  std::size_t m_begin = 0;
  std::size_t m_end = 0;
};

}  // namespace slipstream::net
