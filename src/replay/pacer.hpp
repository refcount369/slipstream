#pragma once

// Wall-time-relative replay: a row stamped 300 ms after the file's first row
// is sent 300 ms after the client started (divided by speed).

#include <chrono>
#include <cstdint>
#include <thread>

namespace slipstream::replay {

class Pacer {
public:
  using clock = std::chrono::steady_clock;

  // speed: 1 = real time, N = N times faster, 0 = no waiting at all
  Pacer(std::uint64_t first_ts_ns, std::uint32_t speed,
        clock::time_point start = clock::now()) noexcept
      : m_first_ts(first_ts_ns), m_speed(speed), m_start(start) {}

  // When the row stamped ts_ns is due. Rows earlier than the first row
  // (an unsorted file) are due immediately rather than in the past.
  [[nodiscard]] clock::time_point due(std::uint64_t ts_ns) const noexcept {
    if (m_speed == 0 || ts_ns <= m_first_ts) {
      return m_start;
    }
    const std::uint64_t offset = (ts_ns - m_first_ts) / m_speed;
    return m_start + std::chrono::nanoseconds{static_cast<std::int64_t>(offset)};
  }

  // feed timestamp the replay has reached at wall time now: due() reversed
  [[nodiscard]] std::uint64_t feed_time(clock::time_point now) const noexcept {
    if (m_speed == 0 || now <= m_start) {
      return m_first_ts;
    }
    const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(now - m_start);
    return m_fisrt_ts + static_cast<std::uint64_t>(elapsed.count()) * m_speed;
  }

  void wait_until_due(std::uint64_t ts_ns) const { std::this_thread::sleep_until(due(ts_ns)); }

private:
  std::uint64_t m_first_ts;
  std::uint32_t m_speed;
  clock::time_point m_start;
};

}  // namespace slipstream::replay
