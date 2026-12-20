#pragma once

// Glue between the codec and a TcpStream: send one message, receive into a parser.

#include <array>
#include <cstddef>
#include <expected>

#include "codec/codec.hpp"
#include "codec/frame_parser.hpp"
#include "net/tcp.hpp"

namespace slipstream::net {

// Encodes into a stack buffer and sends the whole frame. No allocation.
template <codec::WireMessage M>
[[nodiscard]] std::expected<void, NetError> send_message(TcpStream& stream, const M& msg) noexcept {
  std::array<std::byte, codec::kFrameSize<M>> buf{};
  // can't fail: the buffer is exactly one frame
  (void)codec::encode(msg, buf);
  return stream.send_all(buf);
}

// One recv() straight into the parser's free space (no intermediate copy).
// Returns the bytes received; drain frames with parser.next() afterwards.
[[nodiscard]] inline std::expected<std::size_t, NetError> receive(TcpStream& stream,
                                                                  codec::FrameParser& parser) noexcept {
  auto n = stream.recv_some(parser.writable());
  if (n) {
    parser.commit(*n);
  }
  return n;
}

}  // namespace slipstream::net
