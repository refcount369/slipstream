#pragma once

// CSV log of every processed event, in processing (arrival) order.
//
// Every number is the exact integer the engine used (prices x10^4, per-quote
// VWAPs x10^8, the window sum x10^8), so an independent checker can recompute
// and verify each line exactly. Column names follow OpenTelemetry's dotted
// attribute style, so the log could map onto an OTel exporter later.
//
// Lines are formatted into a stack buffer (no allocation) and written through
// a large stdio buffer. The cost of logging on the hot path is measured in M4
// (docs/performance-backlog.md).

#include <cstdint>
#include <cstdio>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>

#include "codec/messages.hpp"
#include "core/int128.hpp"
#include "engine/l1_book.hpp"

namespace slipstream::server {

// what every line records about the state after the event
struct LogState {
  std::uint64_t seq = 0;
  std::uint64_t recv_ns = 0;  // local time since session start (steady clock)
  std::uint64_t now_ns = 0;   // feed clock after this event
  std::size_t evicted = 0;    // entries this event's eviction removed
  std::size_t count = 0;      // entries in the window afterwards
  core::i128 sum_e8 = 0;
  std::optional<std::int64_t> vwap_px;  // window mean, x10^4
  engine::BookState book = engine::BookState::Empty;
  bool late = false;          // stamped earlier than something already seen on its stream
};

class EventLog {
public:
  [[nodiscard]] static std::expected<EventLog, std::string> open(const std::filesystem::path& path);

  void quote(const LogState& s, const codec::Quote& q, std::optional<std::int64_t> quote_vwap_e8);
  void trade(const LogState& s, const codec::Trade& t);
  void flush();

private:
  struct Closer {
    void operator()(std::FILE* f) const noexcept { std::fclose(f); }
  };
  explicit EventLog(std::unique_ptr<std::FILE, Closer> f) noexcept : m_file(std::move(f)) {}

  void write(std::string_view line);

  std::unique_ptr<std::FILE, Closer> m_file;
};

}  // namespace slipstream::server
