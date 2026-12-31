#include "server/event_log.hpp"

#include <array>
#include <charconv>
#include <format>

namespace slipstream::server {

namespace {

constexpr std::string_view kHeader =
    "event.seq,event.recv_ns,net.conn,event.type,feed.ts_ns,clock.now_ns,symbol,"
    "quote.bid_px,quote.bid_qty,quote.ask_px,quote.ask_qty,quote.vwap_e8,"
    "trade.px,trade.qty,trade.aggressor,trade.id,"
    "window.evicted,window.count,window.sum_e8,vwap.px,book.state,event.late\n";

constexpr std::size_t kStdioBuffer = 1 << 20;  // 1 MiB: few write() syscalls

// format_to_n into a fixed stack buffer: no allocation. 512 chars is far more
// than the widest possible line (~300).
using Line = std::array<char, 512>;

// optional integer -> text, or empty for nullopt; to_chars, so no allocation
using Num = std::array<char, 24>;
std::string_view opt(std::optional<std::int64_t> v, Num& buf) noexcept {
  if (!v) {
    return {};
  }
  const auto r = std::to_chars(buf.data(), buf.data() + buf.size(), *v);
  return {buf.data(), static_cast<std::size_t>(r.ptr - buf.data())};
}

}  // namespace

std::expected<EventLog, std::string> EventLog::open(const std::filesystem::path& path) {
  std::unique_ptr<std::FILE, Closer> f{std::fopen(path.c_str(), "w")};
  if (!f) {
    return std::unexpected{std::format("cannot open event log {}", path.string())};
  }
  // libc allocates the buffer once, here at startup
  std::setvbuf(f.get(), nullptr, _IOFBF, kStdioBuffer);
  EventLog log{std::move(f)};
  log.write(kHeader);
  return log;
}

void EventLog::write(std::string_view line) {
  std::fwrite(line.data(), 1, line.size(), m_file.get());
}

void EventLog::flush() { std::fflush(m_file.get()); }

void EventLog::quote(const LogState& s, const codec::Quote& q,
                     std::optional<std::int64_t> quote_vwap_e8) {
  std::array<char, 40> sum_buf{};
  Num qv_buf{};
  Num vwap_buf{};
  Line line{};
  const auto r = std::format_to_n(
      line.data(), line.size(), "{},{},md,quote,{},{},{},{},{},{},{},{},,,,,{},{},{},{},{},{:d}\n", s.seq,
      s.recv_ns, q.ts_ns, s.now_ns, q.symbol.view(), q.bid_px, q.bid_qty, q.ask_px, q.ask_qty,
      opt(quote_vwap_e8, qv_buf), s.evicted, s.count, core::format_i128(s.sum_e8, sum_buf),
      opt(s.vwap_px, vwap_buf), engine::to_string(s.book), s.late);
  write({line.data(), static_cast<std::size_t>(r.out - line.data())});
}

void EventLog::trade(const LogState& s, const codec::Trade& t) {
  std::array<char, 40> sum_buf{};
  Num vwap_buf{};
  Line line{};
  const auto r = std::format_to_n(
      line.data(), line.size(), "{},{},oe,trade,{},{},{},,,,,,{},{},{},{},{},{},{},{},{},{:d}\n", s.seq,
      s.recv_ns, t.ts_ns, s.now_ns, t.symbol.view(), t.px, t.qty, static_cast<char>(t.aggressor),
      t.id, s.evicted, s.count, core::format_i128(s.sum_e8, sum_buf), opt(s.vwap_px, vwap_buf),
      engine::to_string(s.book), s.late);
  write({line.data(), static_cast<std::size_t>(r.out - line.data())});
}

}  // namespace slipstream::server
