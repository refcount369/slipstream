#pragma once

// Wire layout: frame header and body sizes, all derived from each message's kFields.

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>
#include <tuple>

#include "codec/messages.hpp"

namespace slipstream::codec {

inline constexpr std::uint8_t kProtocolVersion = 1;

// 4-byte frame header before every message. body_len excludes the header.
namespace header {
inline constexpr std::size_t body_len = 0;  // uint16
inline constexpr std::size_t msg_type = 2;  // uint8
inline constexpr std::size_t version = 3;   // uint8
inline constexpr std::size_t kSize = 4;
}  // namespace header

template <class M>
concept WireMessage = requires {
  { M::kType } -> std::convertible_to<MsgType>;
  M::kFields;
};

namespace detail {
template <class>
struct member_of;
template <class C, class T>
struct member_of<T C::*> {
  using type = T;
};
template <class P>
using member_t = typename member_of<P>::type;
}  // namespace detail

// body size = sum of the field widths, in kFields order, no padding
template <WireMessage M>
inline constexpr std::size_t kBodySize =
    std::apply([](auto... f) { return (sizeof(detail::member_t<decltype(f)>) + ... + 0); },
               M::kFields);

template <WireMessage M>
inline constexpr std::size_t kFrameSize = header::kSize + kBodySize<M>;

// Checked against the spec's field tables. The spec's headings say Trade is 49
// bytes and NewOrder 42, but their own field tables sum to 41 and 50; the field
// tables are what both sides encode, so they win. (README Assumption: wire sizes.)
static_assert(kBodySize<Quote> == 44);
static_assert(kBodySize<Trade> == 41);
static_assert(kBodySize<Heartbeat> == 8);
static_assert(kBodySize<SessionControl> == 9);
static_assert(kBodySize<NewOrder> == 50);
static_assert(kBodySize<ExecReport> == 30);

// expected body length for a header's msg_type; 0 means unknown type
[[nodiscard]] constexpr std::size_t body_size(MsgType t) noexcept {
  switch (t) {
  case MsgType::Quote:
    return kBodySize<Quote>;
  case MsgType::Trade:
    return kBodySize<Trade>;
  case MsgType::Heartbeat:
    return kBodySize<Heartbeat>;
  case MsgType::SessionControl:
    return kBodySize<SessionControl>;
  case MsgType::NewOrder:
    return kBodySize<NewOrder>;
  case MsgType::ExecReport:
    return kBodySize<ExecReport>;
  }
  return 0;
}

inline constexpr std::size_t kMaxBodySize =
    std::max({kBodySize<Quote>, kBodySize<Trade>, kBodySize<Heartbeat>,
              kBodySize<SessionControl>, kBodySize<NewOrder>, kBodySize<ExecReport>});
static_assert(kMaxBodySize <= UINT16_MAX, "body_len is a uint16");

// A complete, header-validated frame. body points into the FrameParser's buffer.
struct Frame {
  MsgType type;
  std::span<const std::byte> body;
};

}  // namespace slipstream::codec
