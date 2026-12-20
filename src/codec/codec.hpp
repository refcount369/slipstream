#pragma once

// encode / decode / dispatch for every wire message, generated from kFields.

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <tuple>
#include <type_traits>

#include "codec/byte_io.hpp"
#include "codec/error.hpp"
#include "codec/messages.hpp"
#include "codec/wire.hpp"

namespace slipstream::codec {

namespace detail {
// per-field validation on decode: integers take any value, enums must be an
// enumerator, symbols must be canonical
template <class T>
  requires std::is_integral_v<T>
constexpr bool field_ok(T) noexcept {
  return true;
}
template <class E>
  requires std::is_enum_v<E>
constexpr bool field_ok(E e) noexcept {
  return valid(e);
}
constexpr bool field_ok(const Symbol& s) noexcept { return s.canonical(); }
}  // namespace detail

// Writes header + body into out. Returns bytes written (always kFrameSize<M>).
template <WireMessage M>
[[nodiscard]] std::expected<std::size_t, EncodeError> encode(const M& msg,
                                                             std::span<std::byte> out) noexcept {
  if (out.size() < kFrameSize<M>) [[unlikely]] {
    return std::unexpected{EncodeError::BufferTooSmall};
  }

  store_le(out, header::body_len, static_cast<std::uint16_t>(kBodySize<M>));
  store_le(out, header::msg_type, M::kType);
  store_le(out, header::version, kProtocolVersion);

  std::size_t offset = header::kSize;
  auto write = [&](auto field) {
    const auto& value = msg.*field;
    store_le(out, offset, value);
    offset += sizeof(value);
  };
  std::apply([&](auto... fields) { (write(fields), ...); }, M::kFields);

  return kFrameSize<M>;
}

// Decodes a body (header already stripped and validated by FrameParser).
template <WireMessage M>
[[nodiscard]] std::expected<M, DecodeError> decode(std::span<const std::byte> body) noexcept {
  if (body.size() != kBodySize<M>) [[unlikely]] {
    return std::unexpected{DecodeError::BadBodyLen};
  }

  M msg{};
  std::size_t offset = 0;
  bool ok = true;
  auto read = [&](auto field) {
    auto& value = msg.*field;
    using T = std::remove_cvref_t<decltype(value)>;
    value = load_le<T>(body, offset);
    offset += sizeof(T);
    ok = detail::field_ok(value) && ok;
  };
  std::apply([&](auto... fields) { (read(fields), ...); }, M::kFields);

  if (!ok) [[unlikely]] {
    return std::unexpected{DecodeError::BadField};
  }
  return msg;
}

// handler(msg) is called with the decoded message. The handler must accept
// every message type; use `overloaded` with a generic fallback to ignore some.
template <class Handler>
[[nodiscard]] std::expected<void, DecodeError> dispatch(const Frame& frame, Handler&& handler) {
  auto call = [&]<class M>() -> std::expected<void, DecodeError> {
    auto msg = decode<M>(frame.body);
    if (!msg) [[unlikely]] {
      return std::unexpected{msg.error()};
    }
    handler(*msg);
    return {};
  };

  switch (frame.type) {
  case MsgType::Quote:
    return call.template operator()<Quote>();
  case MsgType::Trade:
    return call.template operator()<Trade>();
  case MsgType::Heartbeat:
    return call.template operator()<Heartbeat>();
  case MsgType::SessionControl:
    return call.template operator()<SessionControl>();
  case MsgType::NewOrder:
    return call.template operator()<NewOrder>();
  case MsgType::ExecReport:
    return call.template operator()<ExecReport>();
  }
  return std::unexpected{DecodeError::UnknownType};
}

// overloaded{[](const Quote&){...}, [](const auto&){}} for dispatch handlers
template <class... Fs>
struct overloaded : Fs... {
  using Fs::operator()...;
};

}  // namespace slipstream::codec
