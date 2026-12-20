#include "replay/csv.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <format>
#include <fstream>
#include <limits>
#include <system_error>

#include "codec/symbol.hpp"
#include "core/decimal.hpp"

namespace slipstream::replay {

namespace {


// string_view::substr throws when pos > size; this clamps instead, so the
// parsers can be noexcept without relying on every caller's bounds checks.
constexpr std::string_view sub(std::string_view s, std::size_t pos,
                               std::size_t n = std::string_view::npos) noexcept {
  pos = std::min(pos, s.size());
  return {s.data() + pos, std::min(n, s.size() - pos)};
}
constexpr unsigned kPxDecimals = 4;  // wire prices are fixed point x10^4

bool all_digits(std::string_view s) noexcept {
  for (const char c : s) {
    if (c < '0' || c > '9') {
      return false;
    }
  }
  return true;
}

// strict unsigned parse: digits only, whole string, no overflow
template <class T>
std::expected<T, std::errc> parse_unsigned(std::string_view s) noexcept {
  if (s.empty() || !all_digits(s)) {
    return std::unexpected{std::errc::invalid_argument};
  }
  T value{};
  const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), value);
  if (ec != std::errc{} || ptr != s.data() + s.size()) {
    return std::unexpected{ec == std::errc{} ? std::errc::invalid_argument : ec};
  }
  return value;
}

constexpr std::size_t kMaxColumns = 10;

// Splits on ',' into at most kMaxColumns fields; returns the count, or
// kMaxColumns + 1 if there are too many.
std::size_t split(std::string_view line, std::array<std::string_view, kMaxColumns>& out) noexcept {
  std::size_t n = 0;
  while (true) {
    const std::size_t comma = line.find(',');
    if (n == kMaxColumns) {
      return kMaxColumns + 1;
    }
    out[n++] = sub(line, 0, comma);
    if (comma == std::string_view::npos) {
      return n;
    }
    line.remove_prefix(comma + 1);
  }
}

}  // namespace

std::string_view to_string(CsvError e) noexcept {
  switch (e) {
  case CsvError::BadColumnCount:
    return "wrong number of columns";
  case CsvError::BadTimestamp:
    return "bad timestamp";
  case CsvError::BadType:
    return "type must be Q or T";
  case CsvError::BadSymbol:
    return "bad symbol";
  case CsvError::BadPrice:
    return "bad price";
  case CsvError::BadQty:
    return "bad quantity";
  case CsvError::BadAggressor:
    return "aggressor must be B, S or empty";
  case CsvError::UnexpectedField:
    return "field set that doesn't belong to this row type";
  }
  return "unknown CSV error";
}

std::expected<std::int64_t, CsvError> parse_price(std::string_view s) noexcept {
  const auto px = core::parse_decimal(s, kPxDecimals);
  if (!px) {
    return std::unexpected{CsvError::BadPrice};
  }
  return *px;
}

std::expected<std::uint64_t, CsvError> parse_timestamp(std::string_view s) noexcept {
  if (s.find(':') == std::string_view::npos) {
    auto ns = parse_unsigned<std::uint64_t>(s);
    if (!ns) {
      return std::unexpected{CsvError::BadTimestamp};
    }
    return *ns;
  }

  // HH:MM:SS.fff
  if (s.size() < 8 || s[2] != ':' || s[5] != ':') {
    return std::unexpected{CsvError::BadTimestamp};
  }
  const auto h = parse_unsigned<std::uint64_t>(sub(s, 0, 2));
  const auto m = parse_unsigned<std::uint64_t>(sub(s, 3, 2));
  const auto sec = parse_unsigned<std::uint64_t>(sub(s, 6, 2));
  if (!h || !m || !sec || *h > 23 || *m > 59 || *sec > 59) {
    return std::unexpected{CsvError::BadTimestamp};
  }

  std::uint64_t frac_ns = 0;
  if (s.size() > 8) {
    const std::string_view frac = sub(s, 9);
    if (s[8] != '.' || frac.empty() || frac.size() > 9 || !all_digits(frac)) {
      return std::unexpected{CsvError::BadTimestamp};
    }
    for (std::size_t i = 0; i < 9; ++i) {
      frac_ns = frac_ns * 10 + (i < frac.size() ? static_cast<std::uint64_t>(frac[i] - '0') : 0);
    }
  }

  constexpr std::uint64_t kNsPerSec = 1'000'000'000;
  return ((*h * 60 + *m) * 60 + *sec) * kNsPerSec + frac_ns;
}

std::expected<std::uint32_t, CsvError> parse_qty(std::string_view s) noexcept {
  auto q = parse_unsigned<std::uint32_t>(s);
  if (!q) {
    return std::unexpected{CsvError::BadQty};
  }
  return *q;
}

std::expected<Event, CsvError> parse_row(std::string_view line) noexcept {
  if (!line.empty() && line.back() == '\r') {
    line.remove_suffix(1);
  }

  std::array<std::string_view, kMaxColumns> f{};
  const std::size_t cols = split(line, f);
  if (cols != 9 && cols != 10) {
    return std::unexpected{CsvError::BadColumnCount};
  }

  const auto ts = parse_timestamp(f[0]);
  if (!ts) {
    return std::unexpected{ts.error()};
  }
  const auto symbol = codec::Symbol::from_string(f[2]);
  if (!symbol) {
    return std::unexpected{CsvError::BadSymbol};
  }

  if (f[1] == "Q") {
    if (!f[7].empty() || !f[8].empty() || (cols == 10 && !f[9].empty())) {
      return std::unexpected{CsvError::UnexpectedField};
    }
    const auto bid_px = parse_price(f[3]);
    const auto bid_qty = parse_qty(f[4]);
    const auto ask_px = parse_price(f[5]);
    const auto ask_qty = parse_qty(f[6]);
    if (!bid_px || !ask_px) {
      return std::unexpected{CsvError::BadPrice};
    }
    if (!bid_qty || !ask_qty) {
      return std::unexpected{CsvError::BadQty};
    }
    return codec::Quote{.symbol = *symbol,
                        .ts_ns = *ts,
                        .bid_qty = *bid_qty,
                        .bid_px = *bid_px,
                        .ask_qty = *ask_qty,
                        .ask_px = *ask_px};
  }

  if (f[1] == "T") {
    if (!f[3].empty() || !f[4].empty() || !f[5].empty() || !f[6].empty()) {
      return std::unexpected{CsvError::UnexpectedField};
    }
    const auto px = parse_price(f[7]);
    if (!px) {
      return std::unexpected{CsvError::BadPrice};
    }
    const auto qty = parse_qty(f[8]);
    if (!qty) {
      return std::unexpected{CsvError::BadQty};
    }
    codec::Aggressor aggressor = codec::Aggressor::Unknown;
    if (cols == 10) {
      if (f[9] == "B") {
        aggressor = codec::Aggressor::Buy;
      } else if (f[9] == "S") {
        aggressor = codec::Aggressor::Sell;
      } else if (!f[9].empty()) {
        return std::unexpected{CsvError::BadAggressor};
      }
    }
    return codec::Trade{.symbol = *symbol,
                        .ts_ns = *ts,
                        .qty = *qty,
                        .px = *px,
                        .aggressor = aggressor,
                        .id = 0};  // assigned by load_csv: the CSV has no trade ids
  }

  return std::unexpected{CsvError::BadType};
}

std::uint64_t timestamp_of(const Event& e) noexcept {
  // get_if rather than std::visit: visit can throw bad_variant_access
  if (const auto* q = std::get_if<codec::Quote>(&e)) {
    return q->ts_ns;
  }
  return std::get_if<codec::Trade>(&e)->ts_ns;
}

std::string describe(const LoadError& e) {
  if (e.line == 0) {
    return "could not open file";
  }
  return std::format("line {}: {}", e.line, to_string(e.error));
}

std::expected<std::vector<Event>, LoadError> load_csv(const std::filesystem::path& path) {
  std::ifstream in{path};
  if (!in) {
    return std::unexpected{LoadError{}};
  }

  std::vector<Event> events;
  std::string line;
  std::size_t line_no = 0;
  bool header_seen = false;
  std::int64_t next_trade_id = 1;

  while (std::getline(in, line)) {
    ++line_no;
    const std::string_view view{line};
    if (view.empty() || view == "\r" || view.front() == '#') {
      continue;
    }
    if (!header_seen && view.starts_with("Timestamp,")) {
      header_seen = true;
      continue;
    }
    auto event = parse_row(view);
    if (!event) {
      return std::unexpected{LoadError{.line = line_no, .error = event.error()}};
    }
    // Trade ids are the 1-based order of trades in the file, so a NewOrder's
    // trade_id points back at the row that produced it.
    if (auto* trade = std::get_if<codec::Trade>(&*event)) {
      trade->id = next_trade_id++;
    }
    events.push_back(*event);
  }
  return events;
}

}  // namespace slipstream::replay
