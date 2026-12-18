#include <gtest/gtest.h>

#include <cstddef>
#include <cstring>
#include <vector>

#include "codec/codec.hpp"
#include "codec/frame_parser.hpp"

using namespace slipstream::codec;

namespace {

template <class M>
void append(std::vector<std::byte>& stream, const M& m) {
  const auto old = stream.size();
  stream.resize(old + kFrameSize<M>);
  ASSERT_TRUE(encode(m, std::span{stream}.subspan(old)).has_value());
}

// A quote then a trade, back to back, as one byte stream.
std::vector<std::byte> two_frames() {
  std::vector<std::byte> s;
  append(s, Quote{.symbol = *Symbol::from_string("SYNTH4"), .bid_qty = 1, .ask_qty = 2});
  append(s, Trade{.symbol = *Symbol::from_string("SYNTH4"), .qty = 3, .aggressor = Aggressor::Buy});
  return s;
}

// Drains every complete frame, decoding each, and records what came out.
struct Collected {
  std::vector<Quote> quotes;
  std::vector<Trade> trades;
};

void drain(FrameParser& p, Collected& out) {
  while (true) {
    auto f = p.next();
    ASSERT_TRUE(f.has_value()) << to_string(f.error());
    if (!*f) {
      return;
    }
    auto r = dispatch(**f, overloaded{
                               [&](const Quote& q) { out.quotes.push_back(q); },
                               [&](const Trade& t) { out.trades.push_back(t); },
                               [](const auto&) { FAIL() << "unexpected message type"; },
                           });
    ASSERT_TRUE(r.has_value());
  }
}

std::vector<std::byte> with_header_byte(std::size_t index, std::byte value) {
  auto s = two_frames();
  s[index] = value;
  return s;
}

}  // namespace

// The spec's required test: frames split across recv() boundaries.
// Split the two-frame stream at every possible point.
TEST(FrameParser, ReassemblesAcrossEverySplitPoint) {
  const auto stream = two_frames();
  for (std::size_t split = 0; split <= stream.size(); ++split) {
    FrameParser p;
    Collected got;
    ASSERT_EQ(p.feed(std::span{stream}.first(split)), split);
    drain(p, got);
    ASSERT_EQ(p.feed(std::span{stream}.subspan(split)), stream.size() - split);
    drain(p, got);
    EXPECT_EQ(got.quotes.size(), 1u) << "split at " << split;
    EXPECT_EQ(got.trades.size(), 1u) << "split at " << split;
    EXPECT_EQ(p.buffered(), 0u);
  }
}

TEST(FrameParser, ReassemblesOneByteAtATime) {
  const auto stream = two_frames();
  FrameParser p;
  Collected got;
  for (std::byte b : stream) {
    ASSERT_EQ(p.feed(std::span{&b, 1}), 1u);
    drain(p, got);
  }
  ASSERT_EQ(got.trades.size(), 1u);
  EXPECT_EQ(got.trades[0].qty, 3u);
}

TEST(FrameParser, WritableCommitPathMatchesFeed) {
  const auto stream = two_frames();
  FrameParser p;
  auto dst = p.writable();
  ASSERT_GE(dst.size(), stream.size());
  std::memcpy(dst.data(), stream.data(), stream.size());  // stands in for recv()
  p.commit(stream.size());

  Collected got;
  drain(p, got);
  EXPECT_EQ(got.quotes.size(), 1u);
  EXPECT_EQ(got.trades.size(), 1u);
}

TEST(FrameParser, FeedStopsWhenFullAndResumesAfterDrain) {
  std::vector<std::byte> stream;
  while (stream.size() <= FrameParser::kCapacity) {
    append(stream, Heartbeat{.ts_ns = stream.size()});
  }

  FrameParser p;
  std::size_t fed = 0;
  std::size_t frames = 0;
  while (fed < stream.size()) {
    fed += p.feed(std::span{stream}.subspan(fed));
    while (true) {
      auto f = p.next();
      ASSERT_TRUE(f.has_value());
      if (!*f) {
        break;
      }
      ++frames;
    }
  }
  EXPECT_EQ(frames, stream.size() / kFrameSize<Heartbeat>);
}

TEST(FrameParser, BadVersionIsStickyBeforeBodyArrives) {
  const auto s = with_header_byte(header::version, std::byte{2});
  FrameParser p;
  ASSERT_EQ(p.feed(std::span{s}.first(header::kSize)), header::kSize);  // header only
  EXPECT_EQ(p.next().error(), DecodeError::BadVersion);
  ASSERT_EQ(p.feed(std::span{s}.subspan(header::kSize)), s.size() - header::kSize);
  EXPECT_EQ(p.next().error(), DecodeError::BadVersion);  // still failed
}

TEST(FrameParser, RejectsUnknownTypeAndWrongLength) {
  {
    const auto s = with_header_byte(header::msg_type, std::byte{99});
    FrameParser p;
    (void)p.feed(s);
    EXPECT_EQ(p.next().error(), DecodeError::UnknownType);
  }
  {
    const auto s = with_header_byte(header::body_len, std::byte{43});  // quote is 44
    FrameParser p;
    (void)p.feed(s);
    EXPECT_EQ(p.next().error(), DecodeError::BadBodyLen);
  }
}
