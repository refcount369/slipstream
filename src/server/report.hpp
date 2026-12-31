#pragma once

// End-of-session report. M2 covers the feed and the VWAP; execution figures
// (executed qty, fill price, slippage, participation) arrive with M3, and
// tick-to-order latency with M4.

#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>

namespace slipstream::server {

enum class EndReason : std::uint8_t {
  MdDisconnected,     // market-data client closed: normal end of a replay
  OeDisconnected,     // order-entry client closed: normal end of a replay
  OperatorClose,      // CLOSE typed on the console
  ProtocolViolation,  // malformed frame, or a message type that doesn't belong on that connection
  WindowOverflow,     // VWAP window full: fail closed rather than publish a wrong benchmark
  VwapOutOfRange,     // a quote's VWAP doesn't fit the fixed-point type
  SlowConsumer,       // a client stopped reading and its outgoing buffer filled
  NetworkError,
};

[[nodiscard]] constexpr std::string_view to_string(EndReason r) noexcept {
  switch (r) {
  case EndReason::MdDisconnected:
    return "market-data client disconnected";
  case EndReason::OeDisconnected:
    return "order-entry client disconnected";
  case EndReason::OperatorClose:
    return "operator CLOSE";
  case EndReason::ProtocolViolation:
    return "protocol violation";
  case EndReason::WindowOverflow:
    return "VWAP window overflow";
  case EndReason::VwapOutOfRange:
    return "quote VWAP out of range";
  case EndReason::SlowConsumer:
    return "client not reading (outgoing buffer full)";
  case EndReason::NetworkError:
    return "network error";
  }
  return "unknown";
}

// normal ends exit 0; everything else exits non-zero
[[nodiscard]] constexpr bool is_clean(EndReason r) noexcept {
  return r == EndReason::MdDisconnected || r == EndReason::OeDisconnected ||
         r == EndReason::OperatorClose;
}

struct SessionReport {
  std::string symbol;
  std::uint64_t window_ms = 0;
  std::uint64_t quotes = 0;            // for our symbol, processed
  std::uint64_t quotes_other = 0;      // other symbols, counted and dropped
  std::uint64_t quotes_empty = 0;      // both sides size 0: book updated, no VWAP entry
  std::uint64_t quotes_bad_price = 0;  // price logged but no vwap entry
  std::uint64_t trades = 0;
  std::uint64_t trades_other = 0;
  std::uint64_t quotes_late = 0;       // stamped before an earlier message on the same stream
  std::uint64_t quotes_expired = 0;    // already older than the window: no VWAP entry
  std::uint64_t trades_late = 0;
  std::uint64_t heartbeats = 0;
  std::uint64_t clock_regressions = 0; // events stamped earlier than the feed clock
  std::size_t window_count = 0;        // entries in the window at the end
  std::size_t window_capacity = 0;
  std::optional<std::int64_t> vwap_px; // final window mean, x10^4
  EndReason reason = EndReason::NetworkError;
  std::string detail;
};

void print_report(const SessionReport& r, std::FILE* out);

}  // namespace slipstream::server
