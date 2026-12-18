#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

#include "codec/codec.hpp"

using namespace slipstream::codec;

namespace {

Symbol sym(std::string_view s) { return *Symbol::from_string(s); }

template <class M>
std::vector<std::byte> encode_to_vec(const M& m) {
  std::vector<std::byte> out(kFrameSize<M>);
  auto n = encode(m, out);
  EXPECT_TRUE(n.has_value());
  EXPECT_EQ(*n, kFrameSize<M>);
  return out;
}

template <class M>
std::span<const std::byte> body_of(const std::vector<std::byte>& frame) {
  return std::span{frame}.subspan(header::kSize);
}

template <class M>
void expect_round_trip(const M& m) {
  auto frame = encode_to_vec(m);
  auto back = decode<M>(body_of<M>(frame));
  ASSERT_TRUE(back.has_value()) << to_string(back.error());
  EXPECT_EQ(*back, m);
}

std::vector<std::byte> bytes(std::initializer_list<int> v) {
  std::vector<std::byte> out;
  for (int b : v) {
    out.push_back(static_cast<std::byte>(b));
  }
  return out;
}

}  // namespace

// Round trip alone can't catch a wrong offset (encode and decode would agree on
// the mistake), so pin one message to hand-written spec bytes.
TEST(Wire, QuoteMatchesSpecLayoutByteForByte) {
  const Quote q{.symbol = sym("SYNTH4"),
                .ts_ns = 0x0102030405060708,
                .bid_qty = 7,
                .bid_px = 342000,  // 34.2000
                .ask_qty = 9,
                .ask_px = -1};

  const auto expected = bytes({
      44, 0, 1, 1,                                                // header: len 44, type 1, v1
      'S', 'Y', 'N', 'T', 'H', '4', 0, 0, 0, 0, 0, 0,             // symbol, NUL padded
      0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01,             // ts_ns, little-endian
      7, 0, 0, 0,                                                 // bid_qty
      0xF0, 0x37, 0x05, 0, 0, 0, 0, 0,                            // bid_px 342000 = 0x0537F0
      9, 0, 0, 0,                                                 // ask_qty
      0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,             // ask_px -1
  });
  EXPECT_EQ(encode_to_vec(q), expected);
}

TEST(Codec, RoundTripsEveryMessage) {
  expect_round_trip(Quote{.symbol = sym("SYNTH1"), .ts_ns = 1, .bid_qty = 2, .bid_px = 3,
                          .ask_qty = 4, .ask_px = 5});
  expect_round_trip(Trade{.symbol = sym("ABCDEFGHIJKL"),  // full 12 chars, no NUL
                          .ts_ns = std::numeric_limits<std::uint64_t>::max(),
                          .qty = std::numeric_limits<std::uint32_t>::max(),
                          .px = std::numeric_limits<std::int64_t>::min(),
                          .aggressor = Aggressor::Sell,
                          .id = -42});
  expect_round_trip(Heartbeat{.ts_ns = 123});
  expect_round_trip(SessionControl{.ts_ns = 9, .state = SessionState::Halt});
  expect_round_trip(NewOrder{.client_order_id = 1,
                             .symbol = sym("SYNTH5"),
                             .status = OrderStatus::Accepted,
                             .ts_ns = 2,
                             .trade_id = 3,
                             .side = Side::Sell,
                             .qty = 4,
                             .limit_px = 12'500'000});
  expect_round_trip(ExecReport{.client_order_id = 1,
                               .ts_ns = 2,
                               .status = ExecStatus::Partial,
                               .filled_qty = 3,
                               .avg_px = 4,
                               .reason_code = ReasonCode::Throttle});
}

TEST(Codec, EncodeRejectsShortBuffer) {
  std::array<std::byte, kFrameSize<Heartbeat> - 1> out{};
  auto r = encode(Heartbeat{}, out);
  ASSERT_FALSE(r.has_value());
  EXPECT_EQ(r.error(), EncodeError::BufferTooSmall);
}

TEST(Codec, DecodeRejectsWrongBodyLength) {
  std::array<std::byte, kBodySize<Heartbeat> + 1> body{};
  EXPECT_EQ(decode<Heartbeat>(body).error(), DecodeError::BadBodyLen);
}

TEST(Codec, DecodeRejectsInvalidEnums) {
  auto frame = encode_to_vec(Trade{.symbol = sym("X"), .aggressor = Aggressor::Buy});
  frame[header::kSize + 32] = std::byte{'Z'};  // aggressor offset: 12 + 8 + 4 + 8
  EXPECT_EQ(decode<Trade>(body_of<Trade>(frame)).error(), DecodeError::BadField);

  auto sc = encode_to_vec(SessionControl{});
  sc[header::kSize + 8] = std::byte{3};  // state > CLOSE
  EXPECT_EQ(decode<SessionControl>(body_of<SessionControl>(sc)).error(), DecodeError::BadField);
}

TEST(Codec, DecodeRejectsNonCanonicalSymbols) {
  auto q = encode_to_vec(Quote{.symbol = sym("AB")});
  auto body = [&] { return body_of<Quote>(q); };

  q[header::kSize + 5] = std::byte{'Z'};  // garbage after the NUL padding starts
  EXPECT_EQ(decode<Quote>(body()).error(), DecodeError::BadField);

  q = encode_to_vec(Quote{.symbol = sym("AB")});
  q[header::kSize + 0] = std::byte{0};  // empty symbol
  q[header::kSize + 1] = std::byte{0};
  EXPECT_EQ(decode<Quote>(body()).error(), DecodeError::BadField);

  q = encode_to_vec(Quote{.symbol = sym("AB")});
  q[header::kSize + 1] = std::byte{0x07};  // non-printable
  EXPECT_EQ(decode<Quote>(body()).error(), DecodeError::BadField);
}

TEST(Symbol, FromStringValidates) {
  EXPECT_FALSE(Symbol::from_string("").has_value());
  EXPECT_FALSE(Symbol::from_string("THIRTEENCHARS").has_value());
  EXPECT_FALSE(Symbol::from_string("HAS SPACE").has_value());
  EXPECT_EQ(sym("SYNTH4").view(), "SYNTH4");
  EXPECT_EQ(sym("ABCDEFGHIJKL").view(), "ABCDEFGHIJKL");
}

TEST(Codec, DispatchCallsTheMatchingHandler) {
  auto frame = encode_to_vec(Trade{.symbol = sym("SYNTH4"), .qty = 10});
  const Frame f{.type = MsgType::Trade, .body = body_of<Trade>(frame)};

  int trades = 0;
  int others = 0;
  auto r = dispatch(f, overloaded{
                           [&](const Trade& t) {
                             EXPECT_EQ(t.qty, 10u);
                             ++trades;
                           },
                           [&](const auto&) { ++others; },
                       });
  EXPECT_TRUE(r.has_value());
  EXPECT_EQ(trades, 1);
  EXPECT_EQ(others, 0);
}
