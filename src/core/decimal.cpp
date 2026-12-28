#include "core/decimal.hpp"

#include <algorithm>
#include <limits>

namespace slipstream::core {

namespace {

bool all_digits(std::string_view s) noexcept {
  return std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; });
}

}  // namespace

std::optional<std::int64_t> parse_decimal(std::string_view s, unsigned decimals) noexcept {
  if (decimals > 9) {
    return std::nullopt;
  }
  bool negative = false;
  if (!s.empty() && s.front() == '-') {
    negative = true;
    s.remove_prefix(1);
  }

  const std::size_t dot = s.find('.');
  const std::string_view whole = dot == std::string_view::npos ? s : std::string_view{s.data(), dot};
  const std::string_view frac = dot == std::string_view::npos
                                    ? std::string_view{}
                                    : std::string_view{s.data() + dot + 1, s.size() - dot - 1};
  if (whole.empty() || !all_digits(whole) || !all_digits(frac) || frac.size() > decimals ||
      (dot != std::string_view::npos && frac.empty())) {
    return std::nullopt;
  }

  std::int64_t scale = 1;
  for (unsigned i = 0; i < decimals; ++i) {
    scale *= 10;
  }

  // whole part, checking overflow of whole * scale
  constexpr std::int64_t kMax = std::numeric_limits<std::int64_t>::max();
  std::int64_t units = 0;
  for (const char c : whole) {
    const int digit = c - '0';
    if (units > (kMax / scale - digit) / 10) {
      return std::nullopt;
    }
    units = units * 10 + digit;
  }

  // "2" with 4 decimals -> 2000: right-pad the fraction
  std::int64_t fraction = 0;
  for (unsigned i = 0; i < decimals; ++i) {
    fraction = fraction * 10 + (i < frac.size() ? frac[i] - '0' : 0);
  }

  // units * scale fits on its own; adding the fraction can still overflow
  if (units > (kMax - fraction) / scale) {
     return std::nullopt;
  }
  const std::int64_t value = units * scale + fraction;
  return negative ? -value : value;
}

}  // namespace slipstream::core
