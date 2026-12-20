#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <thread>
#include <vector>

#include "net/message_io.hpp"
#include "net/tcp.hpp"

using namespace slipstream;
using namespace slipstream::net;

namespace {

std::pair<TcpStream, TcpStream> connected_pair() {
  auto listener = TcpListener::bind("127.0.0.1", 0);
  EXPECT_TRUE(listener.has_value());
  auto client = TcpStream::connect("127.0.0.1", listener->port());
  EXPECT_TRUE(client.has_value());
  auto server = listener->accept();
  EXPECT_TRUE(server.has_value());
  return {std::move(*client), std::move(*server)};
}

}  // namespace

TEST(Tcp, ListenerOnPortZeroReportsTheRealPort) {
  auto listener = TcpListener::bind("127.0.0.1", 0);
  ASSERT_TRUE(listener.has_value()) << describe(listener.error());
  EXPECT_NE(listener->port(), 0);
}

TEST(Tcp, MessageRoundTripsOverLoopback) {
  auto [client, server] = connected_pair();
  const codec::Heartbeat hb{.ts_ns = 42};
  ASSERT_TRUE(send_message(client, hb).has_value());

  codec::FrameParser parser;
  std::optional<codec::Frame> frame;
  while (!frame) {
    ASSERT_TRUE(receive(server, parser).has_value());
    auto f = parser.next();
    ASSERT_TRUE(f.has_value());
    frame = *f;
  }
  EXPECT_EQ(codec::decode<codec::Heartbeat>(frame->body)->ts_ns, 42u);
}

TEST(Tcp, HalfCloseIsSeenAsPeerClosedButReplyStillArrives) {
  auto [client, server] = connected_pair();
  ASSERT_TRUE(client.shutdown_write().has_value());

  std::array<std::byte, 16> buf{};
  auto n = server.recv_some(buf);
  ASSERT_FALSE(n.has_value());
  EXPECT_EQ(n.error().kind, NetErrorKind::PeerClosed);

  // the client only closed its sending side: it can still receive
  ASSERT_TRUE(send_message(server, codec::Heartbeat{.ts_ns = 7}).has_value());
  EXPECT_TRUE(client.recv_some(buf).has_value());
}

TEST(Tcp, SendAllDeliversMoreThanTheKernelBufferHolds) {
  auto [client, server] = connected_pair();
  const std::vector<std::byte> big(4 * 1024 * 1024, std::byte{0xAB});

  std::size_t received = 0;
  std::thread reader([&, &srv = server] {
    std::array<std::byte, 65536> buf{};
    while (true) {
      auto n = srv.recv_some(buf);
      if (!n) {
        break;
      }
      received += *n;
    }
  });
  ASSERT_TRUE(client.send_all(big).has_value());  // loops over partial writes
  ASSERT_TRUE(client.shutdown_write().has_value());
  reader.join();
  EXPECT_EQ(received, big.size());
}

TEST(Tcp, WritingToAClosedPeerReturnsResetInsteadOfKillingTheProcess) {
  auto [client, server] = connected_pair();
  { auto gone = std::move(server); }  // peer closes completely

  // The first sends may still succeed (data queues before the RST comes back);
  // keep writing until the error surfaces. Without SIGPIPE suppression this
  // test would kill the whole test binary.
  const std::array<std::byte, 1024> chunk{};
  std::expected<void, NetError> r;
  for (int i = 0; i < 1000 && r.has_value(); ++i) {
    r = client.send_all(chunk);
  }
  ASSERT_FALSE(r.has_value());
  EXPECT_EQ(r.error().kind, NetErrorKind::Reset);
}

TEST(Tcp, ConnectGivesUpWithRefusedWhenNothingListens) {
  std::uint16_t port = 0;
  {
    auto listener = TcpListener::bind("127.0.0.1", 0);
    ASSERT_TRUE(listener.has_value());
    port = listener->port();
  }  // closed again: nothing is listening on port now
  auto s = TcpStream::connect("127.0.0.1", port, RetryPolicy{.max_attempts = 2});
  ASSERT_FALSE(s.has_value());
  EXPECT_EQ(s.error().kind, NetErrorKind::Refused);
}

TEST(Tcp, ConnectRetriesUntilTheServerAppears) {
  std::uint16_t port = 0;
  {
    auto probe = TcpListener::bind("127.0.0.1", 0);
    ASSERT_TRUE(probe.has_value());
    port = probe->port();
  }
  std::thread late_server([port] {
    std::this_thread::sleep_for(std::chrono::milliseconds{150});
    auto listener = TcpListener::bind("127.0.0.1", port);
    ASSERT_TRUE(listener.has_value());
    auto conn = listener->accept();
    EXPECT_TRUE(conn.has_value());
  });
  auto s = TcpStream::connect("127.0.0.1", port);  // default policy: retries for seconds
  EXPECT_TRUE(s.has_value());
  late_server.join();
}

TEST(Tcp, ResolveFailureIsReportedAsResolve) {
  auto s = TcpStream::connect("no-such-host.invalid", 1, RetryPolicy{.max_attempts = 1});
  ASSERT_FALSE(s.has_value());
  EXPECT_EQ(s.error().kind, NetErrorKind::Resolve);
}
