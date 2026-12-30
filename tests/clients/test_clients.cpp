// End-to-end client tests over loopback. The test plays the server: it
// listens, accepts the client, and reads or answers frames on this thread
// while the client runs on another.

#include <gtest/gtest.h>

#include <chrono>
#include <thread>
#include <type_traits>
#include <vector>

#include "clients/md_client.hpp"
#include "clients/oe_client.hpp"
#include "net/message_io.hpp"
#include "replay/csv.hpp"

using namespace slipstream;
using namespace std::chrono_literals;

namespace {

using clock_type = std::chrono::steady_clock;

std::vector<replay::Event> fixture() {
  auto events = replay::load_csv(SLIPSTREAM_TEST_DATA_DIR "/small.csv");
  EXPECT_TRUE(events.has_value());
  return *events;
}

clients::ClientConfig config_for(std::uint16_t port, std::uint32_t speed) {
  clients::ClientConfig cfg;
  cfg.port = port;
  cfg.csv = "unused: events are passed in directly";
  cfg.speed = speed;
  cfg.quiet = true;
  cfg.drain_timeout = 2000ms;
  return cfg;
}

// Reads frames until the client half-closes, calling on_msg for each.
template <class OnMessage>
void serve_until_client_closes(net::TcpStream& conn, OnMessage&& on_msg) {
  codec::FrameParser parser;
  while (true) {
    auto n = net::receive(conn, parser);
    if (!n) {
      ASSERT_EQ(n.error().kind, net::NetErrorKind::PeerClosed) << net::describe(n.error());
      return;
    }
    while (true) {
      auto f = parser.next();
      ASSERT_TRUE(f.has_value());
      if (!*f) {
        break;
      }
      ASSERT_TRUE(codec::dispatch(**f, on_msg).has_value());
    }
  }
}

}  // namespace

TEST(MdClient, SendsEveryQuoteInOrderThenHalfCloses) {
  const auto events = fixture();
  auto listener = net::TcpListener::bind("127.0.0.1", 0);
  ASSERT_TRUE(listener.has_value());

  std::expected<clients::MdStats, std::string> stats;
  std::thread client([&] { stats = clients::run_md_client(config_for(listener->port(), 0), events); });

  auto conn = listener->accept();
  ASSERT_TRUE(conn.has_value());
  std::vector<codec::Quote> quotes;
  serve_until_client_closes(*conn, codec::overloaded{
                                       [&](const codec::Quote& q) { quotes.push_back(q); },
                                       [](const auto&) { FAIL() << "MD client sent a non-quote"; },
                                   });
  { auto close_it = std::move(*conn); }  // server closes: the client's drain ends
  client.join();

  ASSERT_TRUE(stats.has_value()) << stats.error();
  EXPECT_EQ(stats->quotes_sent, 4u);
  EXPECT_TRUE(stats->closed_by_server);
  ASSERT_EQ(quotes.size(), 4u);
  EXPECT_EQ(quotes[0].bid_px, 341800);
  EXPECT_EQ(quotes[1].symbol.view(), "SYNTH1");
  EXPECT_EQ(quotes[3].ask_px, 342200);
}

TEST(MdClient, SymbolFilterSendsOnlyThatSymbol) {
  const auto events = fixture();
  auto listener = net::TcpListener::bind("127.0.0.1", 0);
  ASSERT_TRUE(listener.has_value());

  auto cfg = config_for(listener->port(), 0);
  cfg.symbol = codec::Symbol::from_string("SYNTH4");
  std::expected<clients::MdStats, std::string> stats;
  std::thread client([&] { stats = clients::run_md_client(cfg, events); });

  auto conn = listener->accept();
  ASSERT_TRUE(conn.has_value());
  int synth4 = 0;
  serve_until_client_closes(*conn, codec::overloaded{
                                       [&](const codec::Quote& q) {
                                         EXPECT_EQ(q.symbol.view(), "SYNTH4");
                                         ++synth4;
                                       },
                                       [](const auto&) {},
                                   });
  { auto close_it = std::move(*conn); }
  client.join();
  EXPECT_EQ(synth4, 3);
}

// The spec's main pitfall: rows must go out at their recorded spacing, not
// all at once. The fixture's quotes are at 0, 100, 200 and 600 ms.
TEST(MdClient, PacesQuotesToRecordedTimestamps) {
  const auto events = fixture();
  auto listener = net::TcpListener::bind("127.0.0.1", 0);
  ASSERT_TRUE(listener.has_value());

  std::thread client([&] { (void)clients::run_md_client(config_for(listener->port(), 1), events); });
  auto conn = listener->accept();
  ASSERT_TRUE(conn.has_value());

  std::vector<clock_type::time_point> arrivals;
  serve_until_client_closes(*conn, codec::overloaded{
                                       [&](const codec::Quote&) { arrivals.push_back(clock_type::now()); },
                                       [](const auto&) {},
                                   });
  { auto close_it = std::move(*conn); }
  client.join();

  ASSERT_EQ(arrivals.size(), 4u);
  // never early (a small allowance for scheduling noise), never wildly late
  EXPECT_GE(arrivals[2] - arrivals[0], 195ms);
  EXPECT_GE(arrivals[3] - arrivals[0], 595ms);
  EXPECT_LT(arrivals[3] - arrivals[0], 1500ms);
}

// both clients fill quiet stretches with heartbeats, and no message is ever
// stamped earlier than one sent before it, or the server would end the session
TEST(Clients, HeartbeatsFillGapsWithoutGoingBackwards) {
  const auto events = fixture();
  for (const bool md : {true, false}) {
    auto listener = net::TcpListener::bind("127.0.0.1", 0);
    ASSERT_TRUE(listener.has_value());
    std::uint64_t sent = 0;
    std::thread client([&] {
        if (md) {
          sent = clients::run_md_client(config_for(listener->port(), 1), events)->heartbeats_sent;
        } else {
          sent = clients::run_oe_client(config_for(listener->port(), 1), events)->heartbeats_sent;
        }
    });
    auto conn = listener->accept();
    ASSERT_TRUE(conn.has_value());

    std::uint64_t beats = 0;
    std::uint64_t last = 0;
    serve_until_client_closes(*conn, [&](const auto& m) {
      EXPECT_GE(m.ts_ns, last);
      last = m.ts_ns;
      if constexpr (std::is_same_v<std::decay_t<decltype(m)>, codec::Heartbeat>) {
        ++beats;
      }
    });
    { auto close_it = std::move(*conn); }
    client.join();
    EXPECT_GE(beats, 20u); // 600 ms at one per 10 ms, with room for a slow machine
    EXPECT_EQ(beats, sent);
  }
}

TEST(OeClient, SendsTradesAndCountsTheServersReplies) {
  const auto events = fixture();
  auto listener = net::TcpListener::bind("127.0.0.1", 0);
  ASSERT_TRUE(listener.has_value());

  std::expected<clients::OeStats, std::string> stats;
  std::thread client([&] { stats = clients::run_oe_client(config_for(listener->port(), 0), events); });

  auto conn = listener->accept();
  ASSERT_TRUE(conn.has_value());
  std::uint64_t order_id = 0;
  std::vector<std::int64_t> trade_ids;
  serve_until_client_closes(
      *conn, codec::overloaded{
                 [&](const codec::Trade& t) {
                   trade_ids.push_back(t.id);
                   // accept the first two, reject the third
                   const codec::NewOrder reply{
                       .client_order_id = ++order_id,
                       .symbol = t.symbol,
                       .status = order_id < 3 ? codec::OrderStatus::Accepted
                                              : codec::OrderStatus::Rejected,
                       .ts_ns = t.ts_ns,
                       .trade_id = t.id,
                       .side = codec::Side::Buy,
                       .qty = t.qty,
                       .limit_px = t.px};
                   ASSERT_TRUE(net::send_message(*conn, reply).has_value());
                 },
                 [](const auto&) { FAIL() << "OE client sent a non-trade"; },
             });
  ASSERT_TRUE(net::send_message(*conn, codec::Heartbeat{.ts_ns = 1}).has_value());
  { auto close_it = std::move(*conn); }
  client.join();

  ASSERT_TRUE(stats.has_value()) << stats.error();
  EXPECT_EQ(stats->trades_sent, 3u);
  EXPECT_EQ(stats->accepted, 2u);
  EXPECT_EQ(stats->rejected, 1u);
  EXPECT_EQ(stats->heartbeats, 1u);
  EXPECT_TRUE(stats->closed_by_server);
  EXPECT_EQ(trade_ids, (std::vector<std::int64_t>{1, 2, 3}));
}

// SessionControl CLOSE makes the client stop sending and half-close early.
// Trades are at 150, 250 and 300 ms; CLOSE goes out right after the first.
TEST(OeClient, StopsSendingOnSessionClose) {
  const auto events = fixture();
  auto listener = net::TcpListener::bind("127.0.0.1", 0);
  ASSERT_TRUE(listener.has_value());

  std::expected<clients::OeStats, std::string> stats;
  std::thread client([&] { stats = clients::run_oe_client(config_for(listener->port(), 1), events); });

  auto conn = listener->accept();
  ASSERT_TRUE(conn.has_value());
  int trades_seen = 0;
  serve_until_client_closes(
      *conn, codec::overloaded{
                 [&](const codec::Trade&) {
                   if (++trades_seen == 1) {
                     const codec::SessionControl close{.ts_ns = 0,
                                                       .state = codec::SessionState::Close};
                     ASSERT_TRUE(net::send_message(*conn, close).has_value());
                   }
                 },
                 [](const auto&) {},
             });
  { auto close_it = std::move(*conn); }
  client.join();

  ASSERT_TRUE(stats.has_value()) << stats.error();
  EXPECT_EQ(stats->trades_sent, 1u);
  EXPECT_EQ(stats->session_controls, 1u);
  EXPECT_EQ(trades_seen, 1);
}

// The server ends the session when either client disconnects, so a client must
// not leave when its own rows run out, only when the file does. The fixture's
// last trade is at 300 ms but its last row (a quote) is at 600 ms.
TEST(OeClient, StaysConnectedUntilTheFileEnds) {
  const auto events = fixture();
  auto listener = net::TcpListener::bind("127.0.0.1", 0);
  ASSERT_TRUE(listener.has_value());

  std::thread client([&] { (void)clients::run_oe_client(config_for(listener->port(), 1), events); });
  auto conn = listener->accept();
  ASSERT_TRUE(conn.has_value());
  const auto start = clock_type::now();
  serve_until_client_closes(*conn, codec::overloaded{[](const auto&) {}});
  const auto closed_after = clock_type::now() - start;
  { auto close_it = std::move(*conn); }
  client.join();

  EXPECT_GE(closed_after, 590ms);
}

TEST(OeClient, ReportsConnectFailure) {
  std::uint16_t port = 0;
  {
    auto probe = net::TcpListener::bind("127.0.0.1", 0);
    ASSERT_TRUE(probe.has_value());
    port = probe->port();
  }
  const auto events = fixture();
  auto cfg = config_for(port, 0);
  cfg.retry.max_attempts = 2;  // nothing will ever listen: fail fast
  auto stats = clients::run_oe_client(cfg, events);
  EXPECT_FALSE(stats.has_value());
}
