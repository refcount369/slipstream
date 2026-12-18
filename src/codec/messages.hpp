#pragma once

// Decoded messages (GCMD/1 market data, GCOE/1 order entry).
//
// Each message lists its fields once, in wire order, in kFields. Encoding,
// decoding and the body size are all derived from that list, so there is no
// separate offset table to keep in sync with the struct.

#include <cstdint>
#include <tuple>

#include "codec/symbol.hpp"

namespace slipstream::codec {

// fixed point, x10'000: 101.2500 is 1'012'500
using Price = std::int64_t;

enum class MsgType : std::uint8_t {
  Quote = 1,
  Trade = 2,
  Heartbeat = 3,
  SessionControl = 4,
  NewOrder = 10,
  ExecReport = 11,
};

enum class Aggressor : char { Buy = 'B', Sell = 'S', Unknown = '?' };
enum class Side : char { Buy = 'B', Sell = 'S' };
enum class OrderStatus : char { Accepted = 'A', Rejected = 'R' };
enum class SessionState : std::uint8_t { Open = 0, Halt = 1, Close = 2 };
enum class ExecStatus : std::uint8_t { Ack = 0, Fill = 1, Partial = 2, Reject = 3 };
enum class ReasonCode : std::uint8_t { None = 0, Risk = 1, Price = 2, Size = 3, Throttle = 4 };

// valid(): is a value read off the wire one of the enumerators?
// No default case, so -Wswitch flags a new enumerator that isn't listed here.
constexpr bool valid(Aggressor v) noexcept {
  switch (v) {
  case Aggressor::Buy:
  case Aggressor::Sell:
  case Aggressor::Unknown:
    return true;
  }
  return false;
}
constexpr bool valid(Side v) noexcept {
  switch (v) {
  case Side::Buy:
  case Side::Sell:
    return true;
  }
  return false;
}
constexpr bool valid(OrderStatus v) noexcept {
  switch (v) {
  case OrderStatus::Accepted:
  case OrderStatus::Rejected:
    return true;
  }
  return false;
}
constexpr bool valid(SessionState v) noexcept {
  switch (v) {
  case SessionState::Open:
  case SessionState::Halt:
  case SessionState::Close:
    return true;
  }
  return false;
}
constexpr bool valid(ExecStatus v) noexcept {
  switch (v) {
  case ExecStatus::Ack:
  case ExecStatus::Fill:
  case ExecStatus::Partial:
  case ExecStatus::Reject:
    return true;
  }
  return false;
}
constexpr bool valid(ReasonCode v) noexcept {
  switch (v) {
  case ReasonCode::None:
  case ReasonCode::Risk:
  case ReasonCode::Price:
  case ReasonCode::Size:
  case ReasonCode::Throttle:
    return true;
  }
  return false;
}

// ---- GCMD/1 -----------------------------------------------------------------

struct Quote {
  static constexpr MsgType kType = MsgType::Quote;

  Symbol symbol;
  std::uint64_t ts_ns = 0;
  std::uint32_t bid_qty = 0;
  Price bid_px = 0;
  std::uint32_t ask_qty = 0;
  Price ask_px = 0;

  static constexpr auto kFields = std::tuple{&Quote::symbol, &Quote::ts_ns,   &Quote::bid_qty,
                                             &Quote::bid_px, &Quote::ask_qty, &Quote::ask_px};
  constexpr bool operator==(const Quote&) const noexcept = default;
};

struct Trade {
  static constexpr MsgType kType = MsgType::Trade;

  Symbol symbol;
  std::uint64_t ts_ns = 0;
  std::uint32_t qty = 0;
  Price px = 0;
  Aggressor aggressor = Aggressor::Unknown;
  std::int64_t id = 0;

  static constexpr auto kFields = std::tuple{&Trade::symbol, &Trade::ts_ns,     &Trade::qty,
                                             &Trade::px,     &Trade::aggressor, &Trade::id};
  constexpr bool operator==(const Trade&) const noexcept = default;
};

struct Heartbeat {
  static constexpr MsgType kType = MsgType::Heartbeat;

  std::uint64_t ts_ns = 0;

  static constexpr auto kFields = std::tuple{&Heartbeat::ts_ns};
  constexpr bool operator==(const Heartbeat&) const noexcept = default;
};

struct SessionControl {
  static constexpr MsgType kType = MsgType::SessionControl;

  std::uint64_t ts_ns = 0;
  SessionState state = SessionState::Open;

  static constexpr auto kFields = std::tuple{&SessionControl::ts_ns, &SessionControl::state};
  constexpr bool operator==(const SessionControl&) const noexcept = default;
};

// ---- GCOE/1 -----------------------------------------------------------------

struct NewOrder {
  static constexpr MsgType kType = MsgType::NewOrder;

  std::uint64_t client_order_id = 0;
  Symbol symbol;
  OrderStatus status = OrderStatus::Rejected;
  std::uint64_t ts_ns = 0;
  std::int64_t trade_id = 0;
  Side side = Side::Buy;
  std::uint32_t qty = 0;
  Price limit_px = 0;

  static constexpr auto kFields =
      std::tuple{&NewOrder::client_order_id, &NewOrder::symbol, &NewOrder::status,
                 &NewOrder::ts_ns,           &NewOrder::trade_id, &NewOrder::side,
                 &NewOrder::qty,             &NewOrder::limit_px};
  constexpr bool operator==(const NewOrder&) const noexcept = default;
};

struct ExecReport {
  static constexpr MsgType kType = MsgType::ExecReport;

  std::uint64_t client_order_id = 0;
  std::uint64_t ts_ns = 0;
  ExecStatus status = ExecStatus::Ack;
  std::uint32_t filled_qty = 0;
  Price avg_px = 0;
  ReasonCode reason_code = ReasonCode::None;

  static constexpr auto kFields =
      std::tuple{&ExecReport::client_order_id, &ExecReport::ts_ns,  &ExecReport::status,
                 &ExecReport::filled_qty,      &ExecReport::avg_px, &ExecReport::reason_code};
  constexpr bool operator==(const ExecReport&) const noexcept = default;
};

}  // namespace slipstream::codec
