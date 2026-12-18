#include "codec/frame_parser.hpp"

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstring>

#include "codec/byte_io.hpp"

namespace slipstream::codec {

void FrameParser::compact() noexcept {
  if (m_begin == 0) {
    return;
  }
  const std::size_t n = buffered();
  std::memmove(m_buf.data(), m_buf.data() + m_begin, n);
  m_begin = 0;
  m_end = n;
}

std::size_t FrameParser::feed(std::span<const std::byte> data) noexcept {
  const std::size_t n = std::min(data.size(), kCapacity - buffered());
  if (n == 0) {
    return 0;
  }
  if (kCapacity - m_end < n) {
    compact();
  }
  std::memcpy(m_buf.data() + m_end, data.data(), n);
  m_end += n;
  return n;
}

std::span<std::byte> FrameParser::writable() noexcept {
  compact();
  return std::span{m_buf}.subspan(m_end);
}

void FrameParser::commit(std::size_t n) noexcept {
  assert(n <= kCapacity - m_end);
  m_end += n;
}

std::expected<std::optional<Frame>, DecodeError> FrameParser::next() noexcept {
  if (m_error) [[unlikely]] {
    return std::unexpected{*m_error};
  }
  if (buffered() < header::kSize) {
    return std::nullopt;
  }

  const auto bytes = std::span<const std::byte>{m_buf}.subspan(m_begin, buffered());
  const auto body_len = load_le<std::uint16_t>(bytes, header::body_len);
  const auto type = load_le<MsgType>(bytes, header::msg_type);
  const auto version = load_le<std::uint8_t>(bytes, header::version);

  // Validate the header before waiting for the body: a corrupt stream is
  // rejected as soon as its first 4 bytes arrive.
  auto fail = [this](DecodeError e) -> std::unexpected<DecodeError> {
    m_error = e;
    return std::unexpected{e};
  };
  if (version != kProtocolVersion) [[unlikely]] {
    return fail(DecodeError::BadVersion);
  }
  const std::size_t expected_len = body_size(type);
  if (expected_len == 0) [[unlikely]] {
    return fail(DecodeError::UnknownType);
  }
  if (body_len != expected_len) [[unlikely]] {
    return fail(DecodeError::BadBodyLen);
  }

  const std::size_t frame_size = header::kSize + body_len;
  if (buffered() < frame_size) {
    return std::nullopt;
  }

  const Frame frame{.type = type, .body = bytes.subspan(header::kSize, body_len)};
  m_begin += frame_size;

  // Fully drained: rewind so a stream of whole frames never needs to memmove.
  // The bytes stay where they are, so frame.body is still valid.
  if (m_begin == m_end) {
    m_begin = 0;
    m_end = 0;
  }
  return frame;
}

}  // namespace slipstream::codec
