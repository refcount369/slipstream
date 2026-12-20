#pragma once

// Codec error codes. One byte, trivially copyable: std::expected<T, E> with
// these never allocates, so it is safe on the hot path.

#include <cstdint>
#include <string_view>

namespace slipstream::codec {

// "need more bytes" is not an error: FrameParser::next() returns an empty optional.
enum class DecodeError : std::uint8_t {
  BadVersion,   // header.version != kProtocolVersion
  UnknownType,  // header.msg_type is not a MsgType
  BadBodyLen,   // body length doesn't match the message type
  BadField,     // an enum or symbol field holds a value the protocol doesn't allow
};

enum class EncodeError : std::uint8_t {
  BufferTooSmall,  // output span is shorter than the whole frame
};

[[nodiscard]] constexpr std::string_view to_string(DecodeError e) noexcept {
  switch (e) {
  case DecodeError::BadVersion:
    return "bad protocol version";
  case DecodeError::UnknownType:
    return "unknown message type";
  case DecodeError::BadBodyLen:
    return "body length does not match message type";
  case DecodeError::BadField:
    return "invalid field value";
  }
  return "unknown decode error";
}

[[nodiscard]] constexpr std::string_view to_string(EncodeError e) noexcept {
  switch (e) {
  case EncodeError::BufferTooSmall:
    return "output buffer too small";
  }
  return "unknown encode error";
}

}  // namespace slipstream::codec
