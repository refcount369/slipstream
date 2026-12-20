#include <gtest/gtest.h>

#include <variant>

#include "replay/csv.hpp"

using namespace slipstream;
using namespace slipstream::replay;

TEST(CsvPrice, ConvertsExactlyToFixedPoint) {
  EXPECT_EQ(*parse_price("34.2"), 342000);
  EXPECT_EQ(*parse_price("34.19"), 341900);
  EXPECT_EQ(*parse_price("101.2500"), 1012500);
  EXPECT_EQ(*parse_price("1249"), 12490000);
  EXPECT_EQ(*parse_price("0.0001"), 1);
  EXPECT_EQ(*parse_price("0"), 0);
  EXPECT_EQ(*parse_price("-1.5"), -15000);
  // 0.1 + 0.2 style trap: a double would give 0.30000000000000004
  EXPECT_EQ(*parse_price("0.3"), 3000);
}

TEST(CsvPrice, RejectsMalformedOrTooPrecise) {
  for (const char* bad : {"", "-", ".5", "5.", "1.23456", "1.2.3", "abc", "1e5", " 1.0", "+1"}) {
    EXPECT_FALSE(parse_price(bad).has_value()) << "'" << bad << "'";
  }
  EXPECT_FALSE(parse_price("99999999999999999999").has_value());  // overflow
}

TEST(CsvTimestamp, ParsesClockTimeToNanosSinceMidnight) {
  EXPECT_EQ(*parse_timestamp("00:00:00.000"), 0u);
  EXPECT_EQ(*parse_timestamp("09:30:00.003"), (9 * 3600 + 30 * 60) * 1'000'000'000ULL + 3'000'000);
  EXPECT_EQ(*parse_timestamp("00:00:01"), 1'000'000'000ULL);
  EXPECT_EQ(*parse_timestamp("00:00:00.000000007"), 7u);
  EXPECT_EQ(*parse_timestamp("123456789"), 123456789u);  // already nanoseconds
}

TEST(CsvTimestamp, RejectsMalformed) {
  for (const char* bad :
       {"", "9:30:00.000", "24:00:00.000", "09:60:00.000", "09:30:00.", "09:30:00.1234567890",
        "09-30-00.000", "09:30:00x000", "-5"}) {
    EXPECT_FALSE(parse_timestamp(bad).has_value()) << "'" << bad << "'";
  }
}

TEST(CsvRow, ParsesQuote) {
  auto e = parse_row("09:30:00.173,Q,SYNTH4,34.18,900,34.19,1100,,,");
  ASSERT_TRUE(e.has_value()) << to_string(e.error());
  const auto& q = std::get<codec::Quote>(*e);
  EXPECT_EQ(q.symbol.view(), "SYNTH4");
  EXPECT_EQ(q.bid_px, 341800);
  EXPECT_EQ(q.bid_qty, 900u);
  EXPECT_EQ(q.ask_px, 341900);
  EXPECT_EQ(q.ask_qty, 1100u);
}

TEST(CsvRow, ParsesTradeWithAndWithoutAggressorColumn) {
  auto e = parse_row("09:30:00.190,T,SYNTH2,,,,,248.53,65,B");
  ASSERT_TRUE(e.has_value());
  const auto& t = std::get<codec::Trade>(*e);
  EXPECT_EQ(t.px, 2485300);
  EXPECT_EQ(t.qty, 65u);
  EXPECT_EQ(t.aggressor, codec::Aggressor::Buy);

  auto old = parse_row("09:30:00.190,T,SYNTH2,,,,,248.53,65");  // 9-column format
  ASSERT_TRUE(old.has_value());
  EXPECT_EQ(std::get<codec::Trade>(*old).aggressor, codec::Aggressor::Unknown);
}

TEST(CsvRow, ToleratesWindowsLineEnding) {
  EXPECT_TRUE(parse_row("09:30:00.190,T,SYNTH2,,,,,248.53,65,S\r").has_value());
}

TEST(CsvRow, RejectsBadRows) {
  EXPECT_EQ(parse_row("09:30:00.190,X,SYNTH2,,,,,248.53,65,B").error(), CsvError::BadType);
  EXPECT_EQ(parse_row("09:30:00.190,T,SYNTH2,,,,,248.53,65,Z").error(), CsvError::BadAggressor);
  EXPECT_EQ(parse_row("09:30:00.190,T,,,,,,248.53,65,B").error(), CsvError::BadSymbol);
  EXPECT_EQ(parse_row("09:30:00.190,T,SYNTH2").error(), CsvError::BadColumnCount);
  EXPECT_EQ(parse_row("09:30:00.190,Q,SYNTH4,34.18,900,34.19,,,,").error(), CsvError::BadQty);
  EXPECT_EQ(parse_row("09:30:00.190,Q,SYNTH4,34.18,900,34.19,10,1.0,,").error(),
            CsvError::UnexpectedField);
  EXPECT_EQ(parse_row("09:30:00.190,T,SYNTH2,1.0,,,,248.53,65,B").error(),
            CsvError::UnexpectedField);
  EXPECT_EQ(parse_row("09:30:00.190,T,SYNTH2,,,,,248.53,-65,B").error(), CsvError::BadQty);
}

TEST(CsvLoad, SkipsPreambleAndHeaderAndNumbersTrades) {
  auto events = load_csv(SLIPSTREAM_TEST_DATA_DIR "/small.csv");
  ASSERT_TRUE(events.has_value()) << describe(events.error());
  ASSERT_EQ(events->size(), 7u);

  std::int64_t expected_id = 1;
  int quotes = 0;
  for (const auto& e : *events) {
    if (const auto* t = std::get_if<codec::Trade>(&e)) {
      EXPECT_EQ(t->id, expected_id++);
    } else {
      ++quotes;
    }
  }
  EXPECT_EQ(quotes, 4);
  EXPECT_EQ(expected_id, 4);
}

TEST(CsvLoad, ReportsMissingFile) {
  auto events = load_csv("/nonexistent/file.csv");
  ASSERT_FALSE(events.has_value());
  EXPECT_EQ(events.error().line, 0u);
}
