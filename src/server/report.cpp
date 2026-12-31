#include "server/report.hpp"

#include <format>
#include <print>

namespace slipstream::server {

namespace {

std::string format_px(std::int64_t px) {
  constexpr std::uint64_t kScale = 10'000;
  const bool negative = px < 0;
  const std::uint64_t mag =
      negative ? std::uint64_t{0} - static_cast<std::uint64_t>(px) : static_cast<std::uint64_t>(px);
  return std::format("{}{}.{:04}", negative ? "-" : "", mag / kScale, mag % kScale);
}

}  // namespace

void print_report(const SessionReport& r, std::FILE* out) {
  std::println(out, "=== SLIPSTREAM SESSION REPORT ===");
  std::println(out, "symbol              {}", r.symbol);
  std::println(out, "quotes              {}   (other symbols dropped: {}, empty: {}, bad_price: {})",
               r.quotes, r.quotes_other, r.quotes_empty, r.quotes_bad_price);
  std::println(out, "trades              {}   (other symbols dropped: {})", r.trades, r.trades_other);
  std::println(out, "late events         {} quotes, {} trades   (quotes too old for the window: {})",
               r.quotes_late, r.trades_late, r.quotes_expired);
  std::println(out, "heartbeats          {}", r.heartbeats);
  std::println(out, "clock regressions   {}", r.clock_regressions);
  std::println(out, "vwap window         {} ms, {} of {} slots in use", r.window_ms, r.window_count,
               r.window_capacity);
  std::println(out, "vwap at end         {}", r.vwap_px ? format_px(*r.vwap_px) : std::string{"n/a"});
  std::println(out, "session ended       {}{}{}", to_string(r.reason), r.detail.empty() ? "" : ": ",
               r.detail);
}

}  // namespace slipstream::server
