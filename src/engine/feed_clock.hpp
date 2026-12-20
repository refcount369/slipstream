#pragma once

// "Now" in feed time: the largest event timestamp seen so far, from either
// connection. It never moves backwards.
//
// Events are processed in arrival order. Quotes and trades come from separate
// connections, so a trade stamped 09:30:00.190 can arrive after a quote stamped
// 09:30:00.200. Such an event is still processed, but it doesn't rewind the
// clock (which would un-evict nothing and confuse every later window check);
// it's counted as a regression so the report shows how often it happened.

#include <cstdint>

namespace slipstream::engine {

class FeedClock {
public:
  // Records an event timestamp and returns the (possibly unchanged) now.
  constexpr std::uint64_t observe(std::uint64_t ts_ns) noexcept {
    if (ts_ns < m_now) {
      ++m_regressions;
    } else {
      m_now = ts_ns;
    }
    return m_now;
  }

  [[nodiscard]] constexpr std::uint64_t now() const noexcept { return m_now; }
  [[nodiscard]] constexpr std::uint64_t regressions() const noexcept { return m_regressions; }

private:
  std::uint64_t m_now = 0;
  std::uint64_t m_regressions = 0;
};

}  // namespace slipstream::engine
