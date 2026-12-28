#include <gtest/gtest.h>

#include <limits>

#include "core/decimal.hpp"
#include "core/int128.hpp"

using slipstream::core::format_i128;
using slipstream::core::i128;
using slipstream::core::parse_decimal;

TEST(Decimal, ScalesToRequestedDecimals) {
  EXPECT_EQ(parse_decimal("34.2", 4), 342000);
  EXPECT_EQ(parse_decimal("0.15", 4), 1500);   // --participation-cap
  EXPECT_EQ(parse_decimal("25.5", 2), 2550);   // --band-bps
  EXPECT_EQ(parse_decimal("25", 2), 2500);
  EXPECT_EQ(parse_decimal("7", 0), 7);
  EXPECT_EQ(parse_decimal("-1.5", 4), -15000);
}

TEST(Decimal, RejectsTooManyDecimalsInsteadOfRounding) {
  EXPECT_FALSE(parse_decimal("0.15005", 4).has_value());
  EXPECT_FALSE(parse_decimal("25.55", 1).has_value());
}

TEST(Decimal, RejectsMalformedAndOverflow) {
  for (const char* bad : {"", "-", ".5", "5.", "1.2.3", "1e3", "+1", " 1"}) {
    EXPECT_FALSE(parse_decimal(bad, 4).has_value()) << "'" << bad << "'";
  }
  EXPECT_FALSE(parse_decimal("922337203685478", 4).has_value());  // * 10^4 overflows int64
  EXPECT_TRUE(parse_decimal("922337203685476", 4).has_value());
  EXPECT_FALSE(parse_decimal("1", 10).has_value());  // scale beyond 10^9
}

TEST(Decimal, ChecksTheFractionForOverflow) {
   EXPECT_EQ(parse_decimal("922337203685477.5807", 4), std::numeric_limits<std::int64_t>::max());
   EXPECT_FALSE(parse_decimal("922337203685477.5808", 4).has_value());
   EXPECT_FALSE(parse_decimal("922337203685477.9999", 4).has_value());
   EXPECT_FALSE(parse_decimal("-922337203685477.9999", 4).has_value());
}

TEST(Int128, FormatsAllMagnitudes) {
  std::array<char, 40> buf{};
  EXPECT_EQ(format_i128(0, buf), "0");
  EXPECT_EQ(format_i128(-42, buf), "-42");
  EXPECT_EQ(format_i128(i128{std::numeric_limits<std::int64_t>::max()} * 1000, buf),
            "9223372036854775807000");
  const i128 min = -(i128{1} << 126) * 2;  // the most negative i128
  EXPECT_EQ(format_i128(min, buf), "-170141183460469231731687303715884105728");
}

