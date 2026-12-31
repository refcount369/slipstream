#pragma once
// Top of book (L1) for one symbol: the best bid and best ask.
//
// Each quote is a full snapshot of both sides (the CSV gives the current best
// bid and offer on every row), so an update simply replaces the book, unless
// the quote is older than the one already there. The previous quote is gone 
// the moment the next one arrives; the event log keeps the history
//
// Every quote is stored, including unusual ones, and the state says whether
// the book can be trusted. Decisions (M3) act only on a Valid book.

#include <cstdint>
#include <optional>
#include <string_view>

#include "codec/messages.hpp"

namespace slipstream::engine {

enum class BookState : std::uint8_t {
  BadPrice,
  Empty,     // no quote yet
  OneSided,  // a side has size 0: nobody bidding, or nobody offering
  Locked,    // bid price == ask price
  Crossed,   // bid price > ask price: within one venue, almost always bad data
  Valid,
};

[[nodiscard]] constexpr std::string_view to_string(BookState s) noexcept {
  switch (s) {
  case BookState::Empty:
    return "empty";
  case BookState::BadPrice:
    return "bad_price";
  case BookState::OneSided:
    return "one_sided";
  case BookState::Locked:
    return "locked";
  case BookState::Crossed:
    return "crossed";
  case BookState::Valid:
    return "valid";
  }
  return "unknown";
}

class L1Book {
public:
  constexpr void update(const codec::Quote& q) noexcept {
    if (m_top && q.ts_ns < m_top->ts_ns) {
      return;       // late: the book already shows something newer
    }
    m_top = q;
    m_state = classify(q);
  }

  [[nodiscard]] constexpr BookState state() const noexcept { return m_state; }
  [[nodiscard]] constexpr const std::optional<codec::Quote>& top() const noexcept { return m_top; }

private:
  static constexpr BookState classify(const codec::Quote& q) noexcept {
    if ((q.bid_qty > 0 && q.bid_px <= 0) || (q.ask_qty > 0 && q.ask_px <= 0)) {
        return BookState::BadPrice;
    }
    if (q.bid_qty == 0 || q.ask_qty == 0) {
      return BookState::OneSided;
    }
    if (q.bid_px == q.ask_px) {
      return BookState::Locked;
    }
    if (q.bid_px > q.ask_px) {
      return BookState::Crossed;
    }
    return BookState::Valid;
  }

  std::optional<codec::Quote> m_top;
  BookState m_state = BookState::Empty;
};

}  // namespace slipstream::engine
