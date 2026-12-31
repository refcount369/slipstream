#pragma once

// Rolling window of per-quote VWAPs; the benchmark is their equal-weight mean.
//
// - Fixed capacity, power of two, known at compile time: no allocation ever,
//   and the index wraps with a bitmask.
// - Eviction is lazy: it runs only when an event arrives (evict(now)), never
//   on a timer. Between events nobody reads the VWAP, so nothing needs doing.
// - The running sum is exact: each entry's stored value is subtracted when it
//   leaves, so the only rounding is the per-quote one in quote_vwap().
// - Entries stay sorted by timestamp, even when one arrives late, so the front
//   is always the oldest and eviction never leaves an expired entry behind
// - A full window refuses the entry (fails closed). The caller ends the
//   session: a VWAP missing a quote would be wrong until that quote's time
//   plus the window had passed, and a wrong benchmark is worse than none.

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

#include "core/int128.hpp"
#include "engine/quote_vwap.hpp"
#include "engine/rounding.hpp"

namespace slipstream::engine {

template <std::size_t Capacity>
class VwapWindow {
  static_assert(Capacity > 0 && (Capacity & (Capacity - 1)) == 0,
                "capacity must be a power of two");

public:
  enum class AddResult : std::uint8_t { Added, Full };

  explicit constexpr VwapWindow(std::uint64_t window_ns) noexcept : m_window_ns(window_ns) {}

  // older than the window: ts < now - window (written as ts + window < now so
  // it can't underflow). An entry exactly one window old is still inside
  [[nodiscard]] constexpr bool expired(std::uint64_t ts_ns, std::uint64_t now) const noexcept {
    return ts_ns + m_window_ns < now;
  }

  // drop every expired entry. returns how many were dropped
  constexpr std::size_t evict(std::uint64_t now) noexcept {
    std::size_t dropped = 0;
    while (m_count > 0 && expired(m_buf[m_head].ts_ns, now)) {
      m_sum -= m_buf[m_head].vwap;
      m_head = (m_head + 1) & kMask;
      --m_count;
      ++dropped;
    }
    return dropped;
  }

  // vwap at kVwapScale (x10^8). Call evict(now) first.
  [[nodiscard]] constexpr AddResult add(std::uint64_t ts_ns, std::int64_t vwap) noexcept {
    if (m_count == Capacity) [[unlikely]] {
      return AddResult::Full;
    }
    // walk back from the newest entry, sliding each one that's newer than
    // ts_ns up a slot. An on-time quote stops at the first compare
    std::size_t pos = m_count;
    while (pos > 0 && at(pos - 1).ts_ns > ts_ns) {
      at(pos) = at(pos - 1);
      --pos;
    }
    at(pos) = Entry{.ts_ns = ts_ns, .vwap = vwap};
    m_sum += vwap;
    ++m_count;
    return AddResult::Added;
  }

  [[nodiscard]] constexpr std::size_t count() const noexcept { return m_count; }
  [[nodiscard]] static constexpr std::size_t capacity() noexcept { return Capacity; }

  // Sum of per-quote VWAPs at x10^8. Exact. Decisions compare against
  // sum / count by cross-multiplying, so they never need the division.
  [[nodiscard]] constexpr core::i128 sum() const noexcept { return m_sum; }

  // Mean at the wire price scale (x10^4), rounded to nearest, ties to even.
  // For display and the event log; nullopt when the window is empty.
  [[nodiscard]] constexpr std::optional<std::int64_t> average_px() const noexcept {
    if (m_count == 0) {
      return std::nullopt;
    }
    const auto denom = static_cast<core::i128>(m_count) * kVwapExtra;
    return static_cast<std::int64_t>(div_round_half_even(m_sum, denom));
  }

private:
  struct Entry {
    std::uint64_t ts_ns = 0;
    std::int64_t vwap = 0;
  };
  static constexpr std::size_t kMask = Capacity - 1;

  // the i-th oldest entry; i == m_count is the first free slot
  constexpr Entry& at(std::size_t i) noexcept { return m_buf[(m_head + i) & kMask]; }

  std::array<Entry, Capacity> m_buf{};
  std::size_t m_head = 0;
  std::size_t m_count = 0;
  core::i128 m_sum = 0;
  std::uint64_t m_window_ns;
};

}  // namespace slipstream::engine
