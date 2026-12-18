#pragma once

// Reassembles length-prefixed frames from one TCP byte stream.
//
// Two ways in:
//   feed(bytes)            copies bytes you already have
//   writable() + commit(n) lets recv() write straight into the buffer (no copy)
//
// Frame::body points into this parser's buffer. It stays valid until the next
// feed(), writable() or commit(): those may move buffered bytes to the front.

#include <array>
#include <cstddef>
#include <expected>
#include <optional>
#include <span>

#include "codec/error.hpp"
#include "codec/wire.hpp"

namespace slipstream::codec {

class FrameParser {
public:
  static constexpr std::size_t kCapacity = 4096;
  static_assert(kCapacity >= header::kSize + kMaxBodySize, "must hold the largest frame");

  // Copies as much of data as fits and returns how many bytes were taken.
  // When it returns less than data.size(), drain frames with next() and feed the rest.
  [[nodiscard]] std::size_t feed(std::span<const std::byte> data) noexcept;

  // Free space at the end of the buffer, for recv() to write into.
  // Call commit() next, with no other call on this parser in between.
  [[nodiscard]] std::span<std::byte> writable() noexcept;

  // Marks the first n bytes of the last writable() span as received.
  void commit(std::size_t n) noexcept;

  // Next complete frame, or nullopt if more bytes are needed.
  // Errors are sticky: after a bad header the stream can't be resynced, so every
  // later call returns the same error and the caller should drop the connection.
  [[nodiscard]] std::expected<std::optional<Frame>, DecodeError> next() noexcept;

  // bytes received but not yet returned as part of a frame
  [[nodiscard]] std::size_t buffered() const noexcept { return m_end - m_begin; }

private:
  void compact() noexcept;  // move [m_begin, m_end) to the front

  std::array<std::byte, kCapacity> m_buf{};
  std::size_t m_begin = 0;
  std::size_t m_end = 0;
  std::optional<DecodeError> m_error;
};

}  // namespace slipstream::codec
