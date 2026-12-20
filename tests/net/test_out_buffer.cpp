#include <gtest/gtest.h>

#include <array>
#include <vector>

#include "net/message_io.hpp"
#include "net/out_buffer.hpp"

using namespace slipstream;
using namespace slipstream::net;

TEST(OutBuffer, RefusesWhatDoesNotFitInsteadOfGrowing) {
  OutBuffer<16> out;
  const std::array<std::byte, 10> ten{};
  EXPECT_TRUE(out.append(ten));
  EXPECT_FALSE(out.append(ten));  // 20 > 16
  EXPECT_EQ(out.size(), 10u);
}

TEST(OutBuffer, FlushesThroughANonBlockingSocketUntilEmpty) {
  auto listener = TcpListener::bind("127.0.0.1", 0);
  ASSERT_TRUE(listener.has_value());
  auto client = TcpStream::connect("127.0.0.1", listener->port());
  ASSERT_TRUE(client.has_value());
  auto server = listener->accept();
  ASSERT_TRUE(server.has_value());
  ASSERT_TRUE(server->set_nonblocking().has_value());

  OutBuffer<4096> out;
  for (std::uint64_t i = 0; i < 100; ++i) {
    ASSERT_TRUE(out.append_message(codec::Heartbeat{.ts_ns = i}));
  }
  ASSERT_TRUE(out.flush(*server).has_value());
  EXPECT_TRUE(out.empty());

  codec::FrameParser parser;
  std::uint64_t expected = 0;
  while (expected < 100) {
    ASSERT_TRUE(receive(*client, parser).has_value());
    while (true) {
      auto f = parser.next();
      ASSERT_TRUE(f.has_value());
      if (!*f) {
        break;
      }
      EXPECT_EQ(codec::decode<codec::Heartbeat>((*f)->body)->ts_ns, expected++);
    }
  }
}

// When the peer stops reading, flush() returns success with data still queued
// (would block), rather than blocking the caller.
TEST(OutBuffer, FlushReturnsInsteadOfBlockingWhenThePeerStopsReading) {
  auto listener = TcpListener::bind("127.0.0.1", 0);
  ASSERT_TRUE(listener.has_value());
  auto client = TcpStream::connect("127.0.0.1", listener->port());  // never reads
  ASSERT_TRUE(client.has_value());
  auto server = listener->accept();
  ASSERT_TRUE(server.has_value());
  ASSERT_TRUE(server->set_nonblocking().has_value());

  OutBuffer<64 * 1024> out;
  const std::vector<std::byte> chunk(32 * 1024, std::byte{1});
  bool saw_backpressure = false;
  for (int i = 0; i < 1000 && !saw_backpressure; ++i) {
    if (!out.append(chunk)) {
      saw_backpressure = true;  // kernel buffers full, then ours: a slow consumer
      break;
    }
    ASSERT_TRUE(out.flush(*server).has_value());
  }
  EXPECT_TRUE(saw_backpressure);
  EXPECT_FALSE(out.empty());
}
