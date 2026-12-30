#include "clients/md_client.hpp"

#include <algorithm>
#include <format>
#include <thread>
#include <variant>

#include "codec/frame_parser.hpp"
#include "net/message_io.hpp"
#include "net/wait.hpp"
#include "replay/pacer.hpp"

namespace slipstream::clients {

std::expected<MdStats, std::string> run_md_client(const ClientConfig& cfg,
                                                  std::span<const replay::Event> events) {
  auto stream = net::TcpStream::connect(cfg.host, cfg.port, cfg.retry);
  if (!stream) {
    return std::unexpected{
        std::format("connect to {}:{}: {}", cfg.host, cfg.port, net::describe(stream.error()))};
  }

  MdStats stats;
  if (!events.empty()) {
    using clock = replay::Pacer::clock;
    const replay::Pacer pacer{replay::timestamp_of(events.front()), cfg.speed};
    const bool beats = cfg.speed != 0 && cfg.heartbeat_interval.count() > 0;
    auto next_beat = beats ? clock::now() + cfg.heartbeat_interval : clock::time_point::max();

    // sleeps until the row stamped ts_ns is due, sending heartbeats meanwhile
    // a heartbeat promises that nothing earlier will follow it on this
    // connection. So it is never stamped later than the row we are waiting for
    auto wait_until_due = [&](std::uint64_t ts_ns) -> std::expected<void, net::NetError> {
      const auto due = pacer.due(ts_ns);
      while (next_beat < due) {
        std::this_thread::sleep_until(next_beat);
        const codec::Heartbeat beat{.ts_ns = std::min(pacer.feed_time(clock::now()), ts_ns)};
        if (auto sent = net::send_message(*stream, beat); !sent) {
          return sent;
        }
        ++stats.heartbeats_sent;
        next_beat = clock::now() + cfg.heartbeat_interval;
      }
      std::this_thread::sleep_until(due);
      return {};
    };
    auto send_failed = [&](const net::NetError& e) -> std::expected<MdStats, std::string> {
      if (e.kind == net::NetErrorKind::Reset) {
        stats.closed_by_server = true;
        return stats;
      }
      return std;:unexpected{std::format("send: {}", net::describe(e))};
    };

    for (const auto& event : events) {
      const auto* quote = std::get_if<codec::Quote>(&event);
      if (quote == nullptr || (cfg.symbol && quote->symbol != *cfg.symbol)) {
        continue;
      }
      if (auto waited = waited_until_due(quote->ts_ns); !waited) {
        return send_failed(waited.error());
      }
      if (auto sent = net::send_message(*stream, *quote); !sent) {
        return send_failed(sent.error());
      }
      ++stats.quotes.sent;
    }
    // hand up when the file ends, not when our last quote is sent: the server
    // ends the session when either client disconnects, so leaving early would
    // cut off the OE client's remaining trades
    if (auto waited = wait_until_due(replay::timestamp_of(events.back())); !waited) {
      return send_failed(waited.error());
    }
  }
  // Half-close, then read until the server closes its side. Closing outright
  // could reset the connection while the server still has data in flight.
  if (auto r = stream->shutdown_write(); !r) {
    stats.closed_by_server = r.error().kind == net::NetErrorKind::PeerClosed;
    return stats;  // connection already gone: nothing to drain
  }
  codec::FrameParser parser;
  const auto deadline = std::chrono::steady_clock::now() + cfg.drain_timeout;
  while (true) {
    auto readable = net::wait_readable(*stream, deadline);
    if (!readable || !*readable) {
      break;  // timed out: the server never closed
    }
    auto n = net::receive(*stream, parser);
    if (!n) {
      // a reset also means the server is gone (it closed with our data unread)
      stats.closed_by_server = n.error().kind == net::NetErrorKind::PeerClosed ||
                               n.error().kind == net::NetErrorKind::Reset;
      break;
    }
    // nothing on this connection is acted on; just consume it
    while (true) {
      auto frame = parser.next();
      if (!frame || !*frame) {
        break;
      }
    }
  }
  return stats;
}

}  // namespace slipstream::clients
