#pragma once

// Puts two streams, quotes and trades, into one order by timestamp
//
// Each stream holds at most one event. An event is released only when nothing earlier
// can still arrive on the other stream. How far a stream has got is the newest timestamp
// seen on it, from any message: quotes, trades, heartbeats and other symbols all count
//
// On equal timestamps the quote goes first. The one rule decides both checks:
//    - A quote at T goes once the trade stream has reached T. A trade at T would
//      go after it
//    - A trade at T waits until the quote stream is past T, because another quote at
//      T could still be in its way
//
//  Logic, no I/O with two slots and timestamps, no queue, no allocation

#include <algorithm>
#include <cstdint>
#include <optional>
#include <utility>

#include "codec/messages.hpp"

namespace slipstream::engine {

template <class M>
  struct Held {
    M event{};
    bool late = false;      // stamped earlier than something already seen on its stream
};

class StreamMerge {
public:
  enum class Next : std::uint8_t { Wait, Quote, Trade };

  // slot must be empty: take the held event before holding another
  constexpr void hold(const codec::Quote& q) noexcept {
    m_quote = Held<codec::Quote>{.event = q, .late = q.ts_ns < m_quotes_reached};
    quotes_reached(q.ts_ns);
  }

  constexpr void hold(const codec::Trade& t) noexcept {
    m_trade = Held<codec::Trade>{.event = t, .late = t.ts_ns < m_trades_reached};
    trades_reached(t.ts_ns);
  }
  // progress without an event to hold: a heartbeat or another symbol
  constexpr void quotes_reached(std::uint64_t ts_ns) noexcept {
    m_quotes_reached = std::max(m_quotes_reached, ts_ns);
  }
  constexpr void trades_reached(std::uint64_t ts_ns) noexcept {
    m_trades_reached = std::max(m_trades_reached, ts_ns);
  }

  // The stream has ended so it can't hold the other back
  constexpr void quotes_done() noexcept { m_quotes_done = true; }
  constexpr void trades_done() noexcept { m_trades_done = true; }

  [[nodiscard]] constexpr bool holds_quote() const noexcept { return m_quote.has_value(); }
  [[nodiscard]] constexpr bool holds_trade() const noexcept { return m_trade.has_value(); }

  [[nodiscard]] constexpr Next next() const noexcept {
    const bool quote_ready =
      m_quote && (m_trades_done || m_quote->event.ts_ns <= m_trades_reached);
    const bool trade_ready = 
      m_trade && (m_quotes_done || m_trade->event.ts_ns < m_quotes_reached);
    if (quote_ready && trade_ready) {
      return m_trade->event.ts_ns < m_quote->event.ts_ns ? Next::Trade : Next::Quote;
    }
    if (quote_ready) {
      return Next::Quote;
    }
    return trade_ready ? Next::Trade : Next::Wait;
  }

  // call only when next() says so. Empties the slot
  constexpr Held<codec::Quote> take_quote() noexcept {
    return *std::exchange(m_quote, std::nullopt);
  }
  constexpr Held<codec::Trade> take_trade() noexcept {
    return *std::exchange(m_trade, std::nullopt);
  }

private:
  std::optional<Held<codec::Quote>> m_quote;
  std::optional<Held<codec::Trade>> m_trade;
  std::uint64_t m_quotes_reached = 0;
  std::uint64_t m_trades_reached = 0;
  bool m_quotes_done = false;
  bool m_trades_done = false;
};

}   // namespace slipstream::engine
