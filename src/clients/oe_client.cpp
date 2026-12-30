#include "clients/oe_client.hpp"

#include <algorithm>
#include <format>
#include <optional>
#include <print>
#include <variant>
#include <vector>

#include "clients/display.hpp"
#include "codec/codec.hpp"
#include "codec/frame_parser.hpp"
#include "net/message_io.hpp"
#include "net/wait.hpp"
#include "replay/pacer.hpp"

namespace slipstream::clients {

std::expected<OeStats, std::string> run_oe_client(const ClientConfig& cfg,
                                                  std::span<const replay::Event> events) {
  using clock = std::chrono::steady_clock;

  // Collect this client's rows up front (allocation at startup, not per send).
  std::vector<codec::Trade> trades;
  for (const auto& event : events) {
    if (const auto* t = std::get_if<codec::Trade>(&event);
        t != nullptr && (!cfg.symbol || t->symbol == *cfg.symbol)) {
      trades.push_back(*t);
    }
  }
  // Pace from the file's first row, not the first trade, so the MD and OE
  // clients share one time origin.
  const std::uint64_t first_ts = events.empty() ? 0 : replay::timestamp_of(events.front());
  // Stay connected until the file's last row is due, not just our last trade:
  // the server ends the session when either client leaves.
  const std::uint64_t last_ts = events.empty() ? 0 : replay::timestamp_of(events.back());

  auto stream = net::TcpStream::connect(cfg.host, cfg.port, cfg.retry);
  if (!stream) {
    return std::unexpected{
        std::format("connect to {}:{}: {}", cfg.host, cfg.port, net::describe(stream.error()))};
  }

  const replay::Pacer pacer{first_ts, cfg.speed};
  codec::FrameParser parser;
  OeStats stats;
  std::size_t next = 0;
  bool sending = true;
  clock::time_point drain_deadline{};
  const bool beats = cfg.speed != 0 && cfg.heartbeat_interval.count() > 0;
  auto next_beat = beats ? clock::now() + cfg.heartbeat_interval : clock::time_point::max();

  auto stop_sending = [&] {
    sending = false;
    // server sees end of stream; we keep reading its replies until it closes
    if (auto r = stream->shutdown_write(); r) {
      drain_deadline = clock::now() + cfg.drain_timeout;
    } else {
      drain_deadline = clock::now();  // connection already gone: don't wait
    }
  };

  auto on_message = codec::overloaded{
      [&](const codec::NewOrder& o) {
        ++(o.status == codec::OrderStatus::Accepted ? stats.accepted : stats.rejected);
        if (!cfg.quiet) {
          std::println("{}", describe(o));
        }
      },
      [&](const codec::Heartbeat& h) {
        ++stats.heartbeats;
        std::println("{}", describe(h));  // spec: the OE client prints heartbeats
      },
      [&](const codec::SessionControl& s) {
        ++stats.session_controls;
        std::println("{}", describe(s));
        if (s.state == codec::SessionState::Close && sending) {
          stop_sending();
        }
      },
      [&](const codec::ExecReport& r) {
        ++stats.exec_reports;
        if (!cfg.quiet) {
          std::println("{}", describe(r));
        }
      },
      [&](const auto&) { ++stats.unexpected; },  // Quote / Trade: not for us
  };

  while (true) {
    if (sending && next == trades.size() && clock::now() >= pacer.due(last_ts)) {
      stop_sending();
    }
    if (!sending && clock::now() >= drain_deadline) {
      break;  // the server never closed; give up waiting
    }

    // Sleep until the next trade or heartbeat is due, or the server sends something
    const std::uint64_t next_ts = next < trades.size() ? trades[next].ts_ns : last_ts;
    const auto wake = sending ? std::min(pacer.due(next_ts), next_beat) : drain_deadline;
    auto readable = net::wait_readable(*stream, wake);
    if (!readable) {
      return std::unexpected{std::format("poll: {}", net::describe(readable.error()))};
    }

    if (*readable) {
      auto n = net::receive(*stream, parser);
      if (!n) {
        if (n.error().kind == net::NetErrorKind::PeerClosed) {
          stats.closed_by_server = true;
          break;
        }
        return std::unexpected{std::format("recv: {}", net::describe(n.error()))};
      }
      while (true) {
        auto frame = parser.next();
        if (!frame) {
          return std::unexpected{
              std::format("protocol error from server: {}", codec::to_string(frame.error()))};
        }
        const std::optional<codec::Frame>& ready = *frame;
        if (!ready.has_value()) {
          break;  // need more bytes
        }
        if (auto r = codec::dispatch(*ready, on_message); !r) {
          return std::unexpected{
              std::format("protocol error from server: {}", codec::to_string(r.error()))};
        }
      }
    }

    // poll() rounds to milliseconds, so re-check the clock before sending
    if (sending && next < trades.size() && clock::now() >= pacer.due(trades[next].ts_ns)) {
      if (auto sent = net::send_message(*stream, trades[next]); !sent) {
        if (sent.error().kind == net::NetErrorKind::Reset) {
          stats.closed_by_server = true;
          break;
        }
        return std::unexpected{std::format("send: {}", net::describe(sent.error()))};
      }
      ++stats.trades_sent;
      ++next;
    } else if (sending && clock::now() >= next_beat) {
      // a heartbeat promises that nothing earlier will follow it on this
      // connection, so it is never stamped later than the next trade
      const codec::Heartbeat beat{.ts_ns = std::min(pacer.feed_time(clock::now()), next)};
      if (auto sent = net::send_message(*stream, beat); !sent) {
        if (sent.error().kind == net::NetErrorKind::Reset) {
          stats.closed_by_server = true;
          break;
        }
      }
      return std::unexpected{std::format("send: {}", net::describe(sent.error()))};
    }
    ++stats.heartbeats_sent;
    next_beat = clock::now() + cfg.heartbeat_interval;
  }
  return stats;
}

}  // namespace slipstream::clients
