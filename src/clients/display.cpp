#include "clients/display.hpp"

#include <format>

namespace slipstream::clients {

namespace {

std::string_view side_name(codec::Side s) {
  switch (s) {
  case codec::Side::Buy:
    return "BUY";
  case codec::Side::Sell:
    return "SELL";
  }
  return "?";
}

std::string_view state_name(codec::SessionState s) {
  switch (s) {
  case codec::SessionState::Open:
    return "OPEN";
  case codec::SessionState::Halt:
    return "HALT";
  case codec::SessionState::Close:
    return "CLOSE";
  }
  return "?";
}

std::string_view exec_status_name(codec::ExecStatus s) {
  switch (s) {
  case codec::ExecStatus::Ack:
    return "ACK";
  case codec::ExecStatus::Fill:
    return "FILL";
  case codec::ExecStatus::Partial:
    return "PARTIAL";
  case codec::ExecStatus::Reject:
    return "REJECT";
  }
  return "?";
}

}  // namespace

std::string format_px(std::int64_t px) {
  constexpr std::uint64_t kScale = 10'000;
  // take the sign off first: / and % round toward zero, so -5 % 10000 is -5
  const bool negative = px < 0;
  const std::uint64_t mag =
      negative ? std::uint64_t{0} - static_cast<std::uint64_t>(px) : static_cast<std::uint64_t>(px);
  return std::format("{}{}.{:04}", negative ? "-" : "", mag / kScale, mag % kScale);
}

std::string format_ts(std::uint64_t ts_ns) {
  constexpr std::uint64_t kNsPerMs = 1'000'000;
  constexpr std::uint64_t kNsPerDay = 86'400'000 * kNsPerMs;
  if (ts_ns >= kNsPerDay) {
    return std::format("{}", ts_ns);
  }
  const std::uint64_t ms = ts_ns / kNsPerMs;
  return std::format("{:02}:{:02}:{:02}.{:03}", ms / 3'600'000, ms / 60'000 % 60, ms / 1000 % 60,
                     ms % 1000);
}

std::string describe(const codec::NewOrder& o) {
  return std::format("order #{} {} {} {} {} @ {}  (trade {})", o.client_order_id,
                     o.status == codec::OrderStatus::Accepted ? "ACCEPTED" : "REJECTED",
                     side_name(o.side), o.qty, o.symbol.view(), format_px(o.limit_px), o.trade_id);
}

std::string describe(const codec::Heartbeat& h) {
  return std::format("heartbeat from server (ts {})", format_ts(h.ts_ns));
}

std::string describe(const codec::SessionControl& s) {
  return std::format("session {} (ts {})", state_name(s.state), format_ts(s.ts_ns));
}

std::string describe(const codec::ExecReport& r) {
  return std::format("exec report order #{} {} filled {} @ {} reason {}", r.client_order_id,
                     exec_status_name(r.status), r.filled_qty, format_px(r.avg_px),
                     static_cast<unsigned>(r.reason_code));
}

}  // namespace slipstream::clients
