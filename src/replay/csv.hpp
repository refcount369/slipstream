#pragma once

// Reads the spec's quotes-and-trades CSV into codec messages.
//
// Row format (header: Timestamp,Type,Symbol,BidPrice,BidQty,AskPrice,AskQty,Price,Qty,Aggressor):
//   09:30:00.003,Q,SYNTH3,87.37,55,87.49,50,,,
//   09:30:00.190,T,SYNTH2,,,,,248.53,65,B
// Lines starting with '#' and the header row are skipped. The Aggressor
// column is optional (older files have 9 columns); a missing one is '?'.
//
// Prices are converted to fixed point x10'000 exactly, by parsing digits.
// No floating point is involved, so 34.2 is 342000 and never 341999.

#include <cstdint>
#include <expected>
#include <filesystem>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "codec/messages.hpp"

namespace slipstream::replay {

enum class CsvError : std::uint8_t {
  BadColumnCount,
  BadTimestamp,
  BadType,
  BadSymbol,
  BadPrice,
  BadQty,
  BadAggressor,
  UnexpectedField,  // a quote with trade fields filled in, or the reverse
};

[[nodiscard]] std::string_view to_string(CsvError e) noexcept;

// "34.2" -> 342000. Up to 4 decimal places; more is an error, not a rounding.
[[nodiscard]] std::expected<std::int64_t, CsvError> parse_price(std::string_view s) noexcept;

// "HH:MM:SS.fff" (1-9 fraction digits) -> nanoseconds since midnight,
// or a plain integer, taken as nanoseconds already.
[[nodiscard]] std::expected<std::uint64_t, CsvError> parse_timestamp(std::string_view s) noexcept;

[[nodiscard]] std::expected<std::uint32_t, CsvError> parse_qty(std::string_view s) noexcept;

using Event = std::variant<codec::Quote, codec::Trade>;

// One data row (no trailing newline; a trailing '\r' is tolerated).
[[nodiscard]] std::expected<Event, CsvError> parse_row(std::string_view line) noexcept;

[[nodiscard]] std::uint64_t timestamp_of(const Event& e) noexcept;

struct LoadError {
  std::size_t line = 0;  // 1-based; 0 means the file couldn't be opened
  CsvError error = CsvError::BadColumnCount;
};

[[nodiscard]] std::string describe(const LoadError& e);

// Reads the whole file at startup. Allocation is fine here: it happens once,
// before any message is sent.
[[nodiscard]] std::expected<std::vector<Event>, LoadError> load_csv(
    const std::filesystem::path& path);

}  // namespace slipstream::replay
