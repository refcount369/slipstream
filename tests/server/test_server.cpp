// Server tests over loopback. The test plays both clients with hand-built
// messages, so it controls exactly what arrives on which connection. The
// server runs on its own thread; operator commands go through a pipe that
// stands in for stdin.
//
// The server orders events by timestamp, so it doesn't matter which connection a
// test sends on first. An event is held until the other stream has passed it.

#include <gtest/gtest.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <thread>
#include <vector>

#include "clients/md_client.hpp"
#include "clients/oe_client.hpp"
#include "net/message_io.hpp"
#include "replay/csv.hpp"
#include "server/server.hpp"

using namespace slipstream;
using namespace slipstream::server;
using namespace std::chrono_literals;

namespace {

codec::Symbol sym(std::string_view s) { return *codec::Symbol::from_string(s); }

ServerConfig base_config() {
  ServerConfig cfg;
  cfg.symbol = sym("SYNTH1");
  cfg.max_quantity = 100;
  cfg.participation_cap_bps = 1500;
  cfg.vwap_window_ms = 30'000;
  cfg.band_centibps = 0;
  cfg.md_port = 0;  // OS picks free ports
  cfg.oe_port = 0;
  cfg.drain_timeout = 300ms;  // tests that leave a client open wait this long at the end
  return cfg;
}

codec::Quote quote(std::string_view s, std::uint64_t ts_ns, std::uint32_t bq, std::int64_t bp,
                   std::uint32_t aq, std::int64_t ap) {
  return codec::Quote{.symbol = sym(s), .ts_ns = ts_ns, .bid_qty = bq, .bid_px = bp,
                      .ask_qty = aq, .ask_px = ap};
}

codec::Trade trade(std::string_view s, std::uint64_t ts_ns, std::uint32_t qty, std::int64_t px) {
  return codec::Trade{.symbol = sym(s), .ts_ns = ts_ns, .qty = qty, .px = px,
                      .aggressor = codec::Aggressor::Buy, .id = 1};
}

constexpr std::uint64_t kSec = 1'000'000'000;

// Runs a server on a background thread for the lifetime of the harness.
class Harness {
public:
  explicit Harness(const ServerConfig& cfg) {
    std::array<int, 2> fds{};
    EXPECT_EQ(::pipe(fds.data()), 0);
    m_control_read = fds[0];
    m_control_write = fds[1];
    auto s = Server::create(cfg, m_control_read);
    EXPECT_TRUE(s.has_value()) << (s ? "" : s.error());
    m_server = std::move(*s);
    m_thread = std::thread([this] { m_report = m_server->run(); });
  }

  Harness(const Harness&) = delete;
  Harness& operator=(const Harness&) = delete;
  Harness(Harness&&) = delete;
  Harness& operator=(Harness&&) = delete;

  ~Harness() {
    if (m_thread.joinable()) {
      m_thread.join();
    }
    ::close(m_control_read);
    ::close(m_control_write);
  }

  net::TcpStream connect_md() { return connect(m_server->md_port()); }
  net::TcpStream connect_oe() { return connect(m_server->oe_port()); }
  std::uint16_t md_port() const { return m_server->md_port(); }
  std::uint16_t oe_port() const { return m_server->oe_port(); }

  void command(std::string_view line) {
    ASSERT_EQ(::write(m_control_write, line.data(), line.size()),
              static_cast<ssize_t>(line.size()));
  }

  const SessionReport& finish() {
    m_thread.join();
    return m_report;
  }

private:
  static net::TcpStream connect(std::uint16_t port) {
    auto s = net::TcpStream::connect("127.0.0.1", port, net::RetryPolicy{.max_attempts = 5});
    EXPECT_TRUE(s.has_value());
    return std::move(*s);
  }

  int m_control_read = -1;
  int m_control_write = -1;
  std::unique_ptr<Server> m_server;
  std::thread m_thread;
  SessionReport m_report;
};

template <class M>
void send(net::TcpStream& s, const M& m) {
  ASSERT_TRUE(net::send_message(s, m).has_value());
}

// The session ends once both clients have hung up.
void hang_up(net::TcpStream& md, net::TcpStream& oe) {
  ASSERT_TRUE(md.shutdown_write().has_value());
  ASSERT_TRUE(oe.shutdown_write().has_value());
}

// Reads frames until the server closes, returning every SessionControl seen.
std::vector<codec::SessionControl> read_until_closed(net::TcpStream& s) {
  std::vector<codec::SessionControl> seen;
  codec::FrameParser parser;
  while (true) {
    auto n = net::receive(s, parser);
    if (!n) {
      return seen;
    }
    while (true) {
      auto f = parser.next();
      if (!f || !*f) {
        break;
      }
      (void)codec::dispatch(**f, codec::overloaded{
                                     [&](const codec::SessionControl& c) { seen.push_back(c); },
                                     [](const auto&) {},
                                 });
    }
  }
}

}  // namespace

// The worked example, sent over the wire: $22.22.
TEST(Server, ComputesTheExampleVwap) {
  Harness h{base_config()};
  auto md = h.connect_md();
  auto oe = h.connect_oe();
  send(md, quote("SYNTH1", 1 * kSec, 200, 200'000, 300, 210'000));
  send(md, quote("SYNTH1", 2 * kSec, 250, 220'000, 400, 250'000));
  hang_up(md, oe);

  const auto& r = h.finish();
  EXPECT_EQ(r.reason, EndReason::ClientsFinished);
  EXPECT_EQ(r.quotes, 2u);
  EXPECT_EQ(r.window_count, 2u);
  EXPECT_EQ(r.vwap_px, 222231);  // $22.2231
}

TEST(Server, OtherSymbolsAreCountedAndDropped) {
  Harness h{base_config()};
  auto md = h.connect_md();
  auto oe = h.connect_oe();
  send(md, quote("SYNTH2", 1 * kSec, 10, 100, 10, 101));
  send(md, quote("SYNTH1", 1 * kSec, 10, 100, 10, 102));
  hang_up(md, oe);

  const auto& r = h.finish();
  EXPECT_EQ(r.quotes, 1u);
  EXPECT_EQ(r.quotes_other, 1u);
  EXPECT_EQ(r.vwap_px, 101);
}

TEST(Server, EmptyQuoteUpdatesNothingInTheWindow) {
  Harness h{base_config()};
  auto md = h.connect_md();
  auto oe = h.connect_oe();
  send(md, quote("SYNTH1", 1 * kSec, 0, 100, 0, 101));
  hang_up(md, oe);

  const auto& r = h.finish();
  EXPECT_EQ(r.quotes_empty, 1u);
  EXPECT_EQ(r.window_count, 0u);
  EXPECT_FALSE(r.vwap_px.has_value());
}

TEST(Server, BadPriceQuoteStaysOutOfTheWindow) {
    Harness h{base_config()};
    auto md = h.connect_md();
    auto oe = h.connect_oe();
    send(md, quote("SYNTH1", 1 * kSec, 10, -5, 10, 10));
    hang_up(md, oe);

    const auto& r = h.finish();
    EXPECT_EQ(r.reason, EndReason::ClientsFinished);
    EXPECT_EQ(r.quotes_bad_price, 1u);
    EXPECT_EQ(r.window_count, 0u);
}

// late but still inside the window: it counts and the session carries on
TEST(Server, LateQuoteInsideTheWindowCounts) {
  Harness h{base_config()};
  auto md = h.connect_md();
  auto oe = h.connect_oe();
  send(md, quote("SYNTH1", 2 * kSec, 10, 200, 10, 200));
  send(md, quote("SYNTH1", 1 * kSec, 10, 100, 10, 100));
  hang_up(md, oe);

  const auto& r = h.finish();
  EXPECT_EQ(r.reason, EndReason::ClientsFinished);
  EXPECT_EQ(r.quotes_late, 1u);
  EXPECT_EQ(r.quotes_expired, 0u);
  EXPECT_EQ(r.vwap_px, 150);
}

// counted here means counted and logged but not included in the vwap calc
// unless of course it falls within "late but still in window" range
TEST(Server, QuoteOlderThanTheWindowIsDroppedAndCounted) {
  auto cfg = base_config();
  cfg.vwap_window_ms = 1000;
  Harness h{cfg};
  auto md = h.connect_md();
  auto oe = h.connect_oe();
  send(md, quote("SYNTH1", 5 * kSec, 10, 200, 10, 200));
  send(md, quote("SYNTH1", 1 * kSec, 10, 100, 10, 100));
  hang_up(md, oe);

  const auto& r = h.finish();
  EXPECT_EQ(r.reason, EndReason::ClientsFinished);
  EXPECT_EQ(r.quotes_expired, 1u);
  EXPECT_EQ(r.window_count, 1u);
  EXPECT_EQ(r.vwap_px, 200);
}

TEST(Server, LateTradeIsCountedAndTheSessionContinues) {
  Harness h{base_config()};
  auto md = h.connect_md();
  auto oe = h.connect_oe();
  send(oe, trade("SYNTH1", 2 * kSec, 10, 100));
  send(oe, trade("SYNTH1", 1 * kSec, 10, 100));
  hang_up(md, oe);

  const auto& r = h.finish();
  EXPECT_EQ(r.reason, EndReason::ClientsFinished);
  EXPECT_EQ(r.trades, 2u);
  EXPECT_EQ(r.trades_late, 1u);
}

// A trade after a quiet stretch evicts quotes older than one window.
TEST(Server, TradeAdvancesTheClockAndEvictsStaleQuotes) {
  auto cfg = base_config();
  cfg.vwap_window_ms = 1000;
  Harness h{cfg};
  auto md = h.connect_md();
  auto oe = h.connect_oe();
  send(md, quote("SYNTH1", 0, 10, 100, 10, 101));
  send(oe, trade("SYNTH1", 5 * kSec, 10, 101));
  hang_up(md, oe);

  const auto& r = h.finish();
  EXPECT_EQ(r.reason, EndReason::ClientsFinished);
  EXPECT_EQ(r.trades, 1u);
  EXPECT_EQ(r.window_count, 0u);
  EXPECT_FALSE(r.vwap_px.has_value());
}

// The quote arrives first but is stamped later, so the trade must be processed
// first. Handled in arrival order, the trade would count as a clock regression.
TEST(Server, EventsAreProcessedInTimestampOrder) {
  Harness h{base_config()};
  auto md = h.connect_md();
  auto oe = h.connect_oe();
  send(md, quote("SYNTH1", 5 * kSec, 10, 100, 10, 101));
  std::this_thread::sleep_for(50ms);
  send(oe, trade("SYNTH1", 4 * kSec, 10, 101));
  hang_up(md, oe);

  const auto& r = h.finish();
  EXPECT_EQ(r.quotes, 1u);
  EXPECT_EQ(r.trades, 1u);
  EXPECT_EQ(r.clock_regressions, 0u);
}

TEST(Server, WrongMessageTypeOnAConnectionEndsTheSession) {
  Harness h{base_config()};
  auto md = h.connect_md();
  send(md, trade("SYNTH1", 1 * kSec, 10, 100));  // trades belong on OE

  const auto& r = h.finish();
  EXPECT_EQ(r.reason, EndReason::ProtocolViolation);
}

TEST(Server, MalformedFrameEndsTheSession) {
  Harness h{base_config()};
  auto md = h.connect_md();
  const std::array<std::byte, 4> bad_header{std::byte{44}, std::byte{0}, std::byte{1},
                                            std::byte{9}};  // version 9
  ASSERT_TRUE(md.send_all(bad_header).has_value());

  const auto& r = h.finish();
  EXPECT_EQ(r.reason, EndReason::ProtocolViolation);
}

TEST(Server, FullWindowFailsClosed) {
  Harness h{base_config()};
  auto md = h.connect_md();
  auto oe = h.connect_oe();
  ASSERT_TRUE(oe.shutdown_write().has_value());  // nothing holds the quotes back
  // capacity + 1 quotes, all in the same instant: none can be evicted
  std::vector<std::byte> burst;
  for (std::size_t i = 0; i <= Server::kWindowCapacity; ++i) {
    std::array<std::byte, codec::kFrameSize<codec::Quote>> frame{};
    (void)codec::encode(quote("SYNTH1", 1 * kSec, 10, 100, 10, 101), frame);
    burst.insert(burst.end(), frame.begin(), frame.end());
  }
  ASSERT_TRUE(md.send_all(burst).has_value());

  const auto& r = h.finish();
  EXPECT_EQ(r.reason, EndReason::WindowOverflow);
  EXPECT_EQ(r.window_count, Server::kWindowCapacity);
}

TEST(Server, ClientsMayConnectInEitherOrder) {
  Harness h{base_config()};
  auto oe = h.connect_oe();  // OE first
  auto md = h.connect_md();
  send(md, quote("SYNTH1", 1 * kSec, 10, 100, 10, 102));
  hang_up(md, oe);

  const auto& r = h.finish();
  EXPECT_EQ(r.quotes, 1u);
}

TEST(Server, HaltIsForwardedAndCloseEndsTheSession) {
  Harness h{base_config()};
  auto md = h.connect_md();
  auto oe = h.connect_oe();
  std::this_thread::sleep_for(50ms);  // both accepted before the commands
  h.command("HALT\n");
  h.command("  CLOSE \r\n");  // whitespace and CRLF tolerated

  const auto seen = read_until_closed(oe);  // server half-closes OE at the end
  ASSERT_EQ(seen.size(), 2u);
  EXPECT_EQ(seen[0].state, codec::SessionState::Halt);
  EXPECT_EQ(seen[1].state, codec::SessionState::Close);
  ASSERT_TRUE(oe.shutdown_write().has_value());
  ASSERT_TRUE(md.shutdown_write().has_value());

  const auto& r = h.finish();
  EXPECT_EQ(r.reason, EndReason::OperatorClose);
}

TEST(Server, EventLogRecordsEveryProcessedEventExactly) {
  const auto path = std::filesystem::temp_directory_path() /
                    ("slipstream_test_events_" + std::to_string(::getpid()) + ".csv");
  auto cfg = base_config();
  cfg.event_log = path;
  {
    Harness h{cfg};
    auto md = h.connect_md();
    auto oe = h.connect_oe();
    send(md, quote("SYNTH1", 1 * kSec, 200, 200'000, 300, 210'000));
    send(md, quote("SYNTH2", 1 * kSec, 10, 100, 10, 101));  // dropped: not logged
    send(md, quote("SYNTH1", 2 * kSec, 250, 220'000, 400, 250'000));
    send(oe, trade("SYNTH1", 3 * kSec, 10, 200'000));
    send(oe, trade("SYNTH1", 2 * kSec, 10, 200'000));       // late
    hang_up(md, oe);
    (void)h.finish();
  }

  std::ifstream in{path};
  std::vector<std::string> lines;
  for (std::string line; std::getline(in, line);) {
    lines.push_back(line);
  }
  std::filesystem::remove(path);

  ASSERT_EQ(lines.size(), 5u);  // header + 2 quotes + 2 trades
  EXPECT_TRUE(lines[0].starts_with("event.seq,event.recv_ns,net.conn,event.type"));
  // seq 2: second SYNTH1 quote; its own VWAP, then count 2 and the exact sum
  EXPECT_NE(lines[2].find(",md,quote,2000000000,2000000000,SYNTH1,220000,250,250000,400,"
                          "2384615385,,,,,0,2,4444615385,222231,valid"),
            std::string::npos)
      << lines[2];
  EXPECT_NE(lines[3].find(",oe,trade,3000000000,3000000000,SYNTH1,,,,,,200000,10,B,1,0,2,"),
            std::string::npos)
      << lines[3];
  EXPECT_TRUE(lines[3].ends_with(",valid,0")) << lines[3];
  EXPECT_TRUE(lines[4].ends_with(",valid,1")) << lines[4];
}

// Regression: both clients stop at the file's last timestamp, so one client's
// last messages and the other's disconnect arrive together. Messages already
// sent when the session ends cleanly must still be processed, not dropped.
TEST(Server, MessagesInFlightWhenTheOtherClientLeavesAreStillProcessed) {
  Harness h{base_config()};
  auto md = h.connect_md();
  auto oe = h.connect_oe();
  std::this_thread::sleep_for(50ms);  // both accepted

  std::vector<std::byte> burst;
  for (std::uint64_t i = 0; i < 200; ++i) {
    std::array<std::byte, codec::kFrameSize<codec::Quote>> frame{};
    (void)codec::encode(quote("SYNTH1", i, 10, 100, 10, 102), frame);
    burst.insert(burst.end(), frame.begin(), frame.end());
  }
  ASSERT_TRUE(oe.shutdown_write().has_value());  // OE leaves first...
  ASSERT_TRUE(md.send_all(burst).has_value());   // ...while MD is still sending
  ASSERT_TRUE(md.shutdown_write().has_value());

  const auto& r = h.finish();
  EXPECT_EQ(r.reason, EndReason::ClientsFinished);
  EXPECT_EQ(r.quotes, 200u);
}

// The real client programs' logic against the real server, paced at 1x.
TEST(Server, FullReplayWithTheRealClients) {
  auto events = replay::load_csv(SLIPSTREAM_TEST_DATA_DIR "/small.csv");
  ASSERT_TRUE(events.has_value());
  auto cfg = base_config();
  cfg.symbol = sym("SYNTH4");
  Harness h{cfg};

  clients::ClientConfig ccfg;
  ccfg.csv = "unused";
  ccfg.quiet = true;
  ccfg.drain_timeout = 2000ms;
  auto md_cfg = ccfg;
  md_cfg.port = h.md_port();
  auto oe_cfg = ccfg;
  oe_cfg.port = h.oe_port();

  std::thread md([&] { (void)clients::run_md_client(md_cfg, *events); });
  std::thread oe([&] { (void)clients::run_oe_client(oe_cfg, *events); });
  md.join();
  oe.join();

  const auto& r = h.finish();
  EXPECT_TRUE(is_clean(r.reason)) << to_string(r.reason);
  EXPECT_EQ(r.quotes, 3u);
  EXPECT_EQ(r.quotes_other, 1u);
  EXPECT_EQ(r.trades, 2u);
  EXPECT_EQ(r.trades_other, 1u);
  EXPECT_EQ(r.vwap_px, 341994);  // computed independently with exact fractions
}
