#pragma once

// Exact decimal text -> fixed-point integer. No floating point anywhere.

#include <cstdint>
#include <optional>
#include <string_view>

namespace slipstream::core {

// Parses an optionally negative decimal with at most `decimals` fraction
// digits, scaled by 10^decimals:
//   parse_decimal("34.2", 4)  -> 342000
//   parse_decimal("25.5", 2)  -> 2550
//   parse_decimal("0.15", 4)  -> 1500
// More fraction digits than `decimals` is an error, not a rounding: the
// caller's scale can't represent the value. decimals must be <= 9.
[[nodiscard]] std::optional<std::int64_t> parse_decimal(std::string_view s,
                                                        unsigned decimals) noexcept;

}  // namespace slipstream::core
