#include "server/server.hpp"

#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <format>
#include <print>

#include "codec/codec.hpp"
#include "engine/quote_vwap.hpp"
#include "net/message_io.hpp"

namespace slipstream::server {

namespace {

std::string_view name_of(bool market_data) noexcept {
  return market_data ? "market-data" : "order-entry";
}

std::uint16_t port_of(const std::optional<net::TcpListener>& l) noexcept {
  return l ? l->port() : std::uint16_t{0};
}

std::string_view trim(std::string_view s) noexcept {
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) {
    s.remove_prefix(1);
  }
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) {
    s.remove_suffix(1);
  }
  return s;
}

}  // namespace

// ---- setup ------------------------------------------------------------------

std::expected<std::unique_ptr<Server>, std::string> Server::create(const ServerConfig& cfg,
                                                                   int control_fd) {
  auto loop = EventLoop::create();
  if (!loop) {
    return std::unexpected{std::format("epoll: {}", net::describe(loop.error()))};
  }
  auto md = net::TcpListener::bind(cfg.md_host, cfg.md_port);
  if (!md) {
    return std::unexpected{std::format("market-data listener {}:{}: {}", cfg.md_host, cfg.md_port,
                                       net::describe(md.error()))};
  }
  auto oe = net::TcpListener::bind(cfg.oe_host, cfg.oe_port);
  if (!oe) {
    return std::unexpected{std::format("order-entry listener {}:{}: {}", cfg.oe_host, cfg.oe_port,
                                       net::describe(oe.error()))};
  }
  if (!md->set_nonblocking() || !oe->set_nonblocking()) {
    return std::unexpected{std::string{"could not make listeners non-blocking"}};
  }

  std::optional<EventLog> log;
  if (cfg.event_log) {
    auto opened = EventLog::open(*cfg.event_log);
    if (!opened) {
      return std::unexpected{opened.error()};
    }
    log.emplace(std::move(*opened));
  }

  const int md_fd = md->native_handle();
  const int oe_fd = oe->native_handle();
  // NOLINTNEXTLINE(modernize-make-unique): the constructor is private
  std::unique_ptr<Server> server{
      new Server(cfg, std::move(*loop), std::move(*md), std::move(*oe), std::move(log), control_fd)};

  if (!server->m_loop.add(md_fd, kMdListener) || !server->m_loop.add(oe_fd, kOeListener)) {
    return std::unexpected{std::string{"could not register listeners with epoll"}};
  }
  if (control_fd >= 0) {
    if (auto r = server->m_loop.add(control_fd, kControl); !r) {
      // epoll can't watch regular files (stdin redirected from a file)
      if (r.error().errno_value != EPERM) {
        return std::unexpected{std::format("control input: {}", net::describe(r.error()))};
      }
      std::println(stderr, "note: stdin is not a terminal or pipe; HALT/OPEN/CLOSE disabled");
      server->m_control_fd = -1;
    }
  }
  return server;
}

Server::Server(const ServerConfig& cfg, EventLoop loop, net::TcpListener md, net::TcpListener oe,
               std::optional<EventLog> log, int control_fd)
    : m_cfg(cfg),
      m_loop(std::move(loop)),
      m_md_listener(std::move(md)),
      m_oe_listener(std::move(oe)),
      m_md_port(port_of(m_md_listener)),
      m_oe_port(port_of(m_oe_listener)),
      m_control_fd(control_fd),
      m_window(cfg.vwap_window_ms * 1'000'000),
      m_log(std::move(log)) {
  m_report.symbol = std::string{cfg.symbol.view()};
  m_report.window_ms = cfg.vwap_window_ms;
  m_report.window_capacity = kWindowCapacity;
}

// ---- main loop --------------------------------------------------------------

SessionReport Server::run() {
  m_start = std::chrono::steady_clock::now();
  while (m_state == State::Running) {
    auto ready = m_loop.wait(-1);  // sleep until something happens
    if (!ready) {
      end(EndReason::NetworkError, std::format("epoll_wait: {}", net::describe(ready.error())));
      break;
    }
    for (const auto& r : *ready) {
      on_ready(r);
      if (m_state != State::Running) {
        break;
      }
    }
  }
  if (m_state == State::Draining) {
    drain();
  }
  close_all();

  m_report.clock_regressions = m_clock.regressions();
  m_report.window_count = m_window.count();
  m_report.vwap_px = m_window.average_px();
  if (m_log) {
    m_log->flush();
  }
  return m_report;
}

void Server::on_ready(const EventLoop::Ready& r) {
  switch (r.token) {
  case kMdListener:
  case kOeListener:
    accept_client(static_cast<Token>(r.token));
    break;
  case kMd:
  case kOe:
    if (r.writable) {
      flush_client(static_cast<Token>(r.token));
    }
    if (r.readable && m_state != State::Stopping) {
      read_client(static_cast<Token>(r.token));
    }
    break;
  case kControl:
    read_control();
    break;
  default:
    break;
  }
}

void Server::accept_client(Token listener_token) {
  auto& listener = listener_token == kMdListener ? m_md_listener : m_oe_listener;
  if (!listener) {
    return;
  }
  auto stream = listener->accept();
  if (!stream) {
    if (stream.error().kind != net::NetErrorKind::WouldBlock) {
      end(EndReason::NetworkError, std::format("accept: {}", net::describe(stream.error())));
    }
    return;
  }
  const Token which = listener_token == kMdListener ? kMd : kOe;
  if (!stream->set_nonblocking()) {
    end(EndReason::NetworkError, "could not make client socket non-blocking");
    return;
  }
  auto& c = conn(which);
  c.emplace(std::move(*stream));
  if (!m_loop.add(c->stream.native_handle(), which)) {
    end(EndReason::NetworkError, "could not register client with epoll");
    return;
  }
  // one client per role: stop listening once it has connected
  m_loop.remove(listener->native_handle());
  listener.reset();
  std::println("{} client connected", name_of(which == kMd));
}

void Server::read_client(Token which) {
  auto& c = conn(which);
  if (!c) {
    return;
  }

  // one recv() per wake-up: level-triggered epoll reports the socket again if
  // more is waiting, which also keeps one busy client from starving the other
  auto n = net::receive(c->stream, c->parser);
  m_rx_ns = static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - m_start)
          .count());
  if (!n) {
    switch (n.error().kind) {
    case net::NetErrorKind::WouldBlock:
      return;
    case net::NetErrorKind::PeerClosed:
      c->peer_closed = true;
      end(which == kMd ? EndReason::MdDisconnected : EndReason::OeDisconnected);
      return;
    default:
      c->peer_closed = true;  // unusable either way
      end(EndReason::NetworkError, std::format("{}: {}", name_of(which == kMd), net::describe(n.error())));
      return;
    }
  }

  while (m_state != State::Stopping && !c->peer_closed) {
    auto frame = c->parser.next();
    if (!frame) {
      c->peer_closed = true;  // a broken stream can't be read further
      end(EndReason::ProtocolViolation,
          std::format("{} connection: {}", name_of(which == kMd), codec::to_string(frame.error())));
      return;
    }
    const std::optional<codec::Frame>& ready = *frame;
    if (!ready.has_value()) {
      return;  // need more bytes
    }

    // Each connection may only carry its own message types. Anything else
    // means a broken or misdirected client: drop the session (fail closed).
    auto wrong_type = [this, which, &c](const auto&) {
      c->peer_closed = true;
      end(EndReason::ProtocolViolation,
          std::format("{} connection sent a message type it may not send", name_of(which == kMd)));
    };
    
    // merge of the two streams relies on each one being sorted
    auto in_order = [this, which, &c](std::uint64_t ts_ns) {
      if (ts_ns < c->last_ts_ns) {
        c->peer_closed = true;
        end(EndReason::ProtocolViolation,
            std::format("{} timestamps went backwards: {} after {}", name_of(which == kMd), ts_ns,
                        c->last_ts_ns));
        return false;
      }
      c->last_ts_ns = ts_ns;
      return true;
    };
    auto on_heartbeat = [this, &in_order](const codec::Heartbeat& h) {
      if (in_order(h.ts_ns)) {
        ++m_report.heartbeats;
      }
    };

    std::expected<void, codec::DecodeError> handled;
    if (which == kMd) {
      handled = codec::dispatch(*ready, codec::overloaded{
                                            [this, &in_order](const codec::Quote& q) {
                                              if (in_order(q.ts_ns)) {
                                                on_quote(q);
                                              }
                                            },
                                            on_heartbeat,
                                            wrong_type,
                                        });
    } else {
      handled = codec::dispatch(*ready, codec::overloaded{
                                            [this, &in_order](const codec::Trade& t) {
                                              if (in_order(t.ts_ns)) {
                                                on_trade(t);
                                              }
                                            },
                                            on_heartbeat,
                                            wrong_type,
                                        });
    }
                                          

    if (!handled) {
      c->peer_closed = true;
      end(EndReason::ProtocolViolation,
          std::format("{} connection: {}", name_of(which == kMd), codec::to_string(handled.error())));
      return;
    }
  }
}

void Server::flush_client(Token which) {
  auto& c = conn(which);
  if (!c) {
    return;
  }
  if (auto r = c->out.flush(c->stream); !r) {
    end(EndReason::NetworkError, std::format("{}: {}", name_of(which == kMd), net::describe(r.error())));
    return;
  }
  // ask epoll for writability only while something is queued
  const bool want = !c->out.empty();
  if (want != c->want_write) {
    c->want_write = want;
    if (!m_loop.modify(c->stream.native_handle(), which, want)) {
      end(EndReason::NetworkError, "could not update epoll interest");
    }
  }
}

void Server::send_to_oe(const codec::SessionControl& msg) {
  if (!m_oe) {
    return;
  }
  if (!m_oe->out.append_message(msg)) {
    end(EndReason::SlowConsumer);
    return;
  }
  flush_client(kOe);
}

// ---- operator console -------------------------------------------------------

void Server::read_control() {
  std::array<char, 256> buf{};
  const ssize_t n = ::read(m_control_fd, buf.data(), buf.size());
  if (n < 0 && (errno == EINTR || errno == EAGAIN)) {
    return;
  }
  if (n <= 0) {  // end of input (or an error): stop watching it
    m_loop.remove(m_control_fd);
    m_control_fd = -1;
    return;
  }
  for (std::size_t i = 0; i < static_cast<std::size_t>(n) && m_state == State::Running; ++i) {
    const char ch = buf.at(i);
    if (ch == '\n') {
      handle_command(trim({m_cmd.data(), m_cmd_len}));
      m_cmd_len = 0;
    } else if (m_cmd_len < m_cmd.size()) {
      m_cmd.at(m_cmd_len++) = ch;
    }
  }
}

void Server::handle_command(std::string_view cmd) {
  if (cmd.empty()) {
    return;
  }
  if (cmd == "HALT") {
    m_halted = true;
    std::println("session HALT: new orders stop, the VWAP keeps updating");
    send_to_oe(codec::SessionControl{.ts_ns = m_clock.now(), .state = codec::SessionState::Halt});
  } else if (cmd == "OPEN") {
    m_halted = false;
    std::println("session OPEN");
    send_to_oe(codec::SessionControl{.ts_ns = m_clock.now(), .state = codec::SessionState::Open});
  } else if (cmd == "CLOSE") {
    send_to_oe(codec::SessionControl{.ts_ns = m_clock.now(), .state = codec::SessionState::Close});
    end(EndReason::OperatorClose);
  } else {
    std::println(stderr, "unknown command '{}' (HALT, OPEN, CLOSE)", cmd);
  }
}

// ---- market data and trades -------------------------------------------------

void Server::on_quote(const codec::Quote& q) {
  if (q.symbol != m_cfg.symbol) {
    ++m_report.quotes_other;  // counted, then gone with this stack frame
    return;
  }
  ++m_report.quotes;

  const std::uint64_t now = m_clock.observe(q.ts_ns);
  const std::size_t evicted = m_window.evict(now);
  m_book.update(q);

  std::optional<std::int64_t> entered;
  const auto vwap = engine::quote_vwap(q);
  if (vwap) {
    if (m_window.add(q.ts_ns, *vwap) == decltype(m_window)::AddResult::Full) {
      end(EndReason::WindowOverflow,
          std::format("{} entries within {} ms at feed time {} ns", kWindowCapacity,
                      m_cfg.vwap_window_ms, q.ts_ns));
    } else {
      entered = *vwap;
    }
  } else if (vwap.error() == engine::QuoteVwapError::EmptyQuote) {
    ++m_report.quotes_empty;
  } else if (vwap.error() == engine::QuoteVwapError::BadPrice) {
      ++m_report.quotes_bad_price;
  } else {
    end(EndReason::VwapOutOfRange, std::format("quote at feed time {} ns", q.ts_ns));
  }

  if (m_log) {
    m_log->quote(log_state(evicted), q, entered);
  }
}

void Server::on_trade(const codec::Trade& t) {
  if (t.symbol != m_cfg.symbol) {
    ++m_report.trades_other;
    return;
  }
  ++m_report.trades;

  // A trade advances "now" too: after a quiet stretch with no quotes, it must
  // not be judged against quotes older than one window.
  const std::uint64_t now = m_clock.observe(t.ts_ns);
  const std::size_t evicted = m_window.evict(now);
  // M3: decide here and queue a NewOrder (rejecting everything while m_halted)

  if (m_log) {
    m_log->trade(log_state(evicted), t);
  }
}

LogState Server::log_state(std::size_t evicted) noexcept {
  return LogState{
      .seq = ++m_seq,
      .recv_ns = m_rx_ns,
      .now_ns = m_clock.now(),
      .evicted = evicted,
      .count = m_window.count(),
      .sum_e8 = m_window.sum(),
      .vwap_px = m_window.average_px(),
      .book = m_book.state(),
  };
}

// ---- ending -----------------------------------------------------------------

void Server::end(EndReason reason, std::string detail) {
  if (m_state != State::Running) {
    // The first reason wins. An error while draining still stops at once:
    // fail closed beats finishing the drain.
    if (m_state == State::Draining && !is_clean(reason)) {
      m_state = State::Stopping;
    }
    return;
  }
  m_report.reason = reason;
  m_report.detail = std::move(detail);
  m_state = is_clean(reason) ? State::Draining : State::Stopping;
  m_shutdown_deadline = std::chrono::steady_clock::now() + m_cfg.drain_timeout;
}

// Clean end. Both clients stop at the file's last timestamp, so the last
// message from one and the disconnect of the other arrive almost together.
// Ending at the first disconnect would drop whatever the other client still
// had in flight. Instead: stop accepting new clients and commands, and keep
// processing the remaining client until it closes, or the drain timeout passes.
void Server::drain() {
  for (auto* listener : {&m_md_listener, &m_oe_listener}) {
    if (*listener) {
      m_loop.remove((*listener)->native_handle());
      listener->reset();
    }
  }
  if (m_control_fd >= 0) {
    m_loop.remove(m_control_fd);
    m_control_fd = -1;
  }

  if (m_md && !m_md->peer_closed && !m_md->stream.shutdown_write()) {
    m_md->peer_closed = true;  // MD expects nothing from us: FIN is the whole message
  }
  // No SessionControl CLOSE to the OE client here (an operator CLOSE already
  // sent one). When a client leaves because its data ran out, the other is
  // finishing the same file at the same instant: a CLOSE could reach it a few
  // microseconds before its own last trade is due and cut that trade off. It
  // closes by itself; the drain timeout bounds the wait if it doesn't.

  const auto deadline =
      m_shutdown_deadline.value_or(std::chrono::steady_clock::now() + m_cfg.drain_timeout);
  auto open = [this] { return (m_md && !m_md->peer_closed) || (m_oe && !m_oe->peer_closed); };
  while (open() && m_state == State::Draining) {
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
        deadline - std::chrono::steady_clock::now());
    if (left.count() <= 0) {
      break;
    }
    auto ready = m_loop.wait(static_cast<int>(left.count()));
    if (!ready) {
      break;
    }
    for (const auto& r : *ready) {
      if (r.token == kMd || r.token == kOe) {
        on_ready(r);  // same processing as while running
      }
    }
  }
}

// Final close: flush what's queued, half-close each connection still open
// (FIN), then read and discard until each client closes its side or the drain
// timeout passes. Closing outright with unread data would make the kernel send
// a reset, which the client sees as an error instead of a clean end.
void Server::close_all() {
  for (auto* listener : {&m_md_listener, &m_oe_listener}) {
    if (*listener) {
      m_loop.remove((*listener)->native_handle());
      listener->reset();
    }
  }
  if (m_control_fd >= 0) {
    m_loop.remove(m_control_fd);
    m_control_fd = -1;
  }

  auto half_close = [](Connection& c) {
    if (!c.stream.shutdown_write()) {
      c.peer_closed = true;  // already gone
    }
  };
  for (const Token which : {kMd, kOe}) {
    auto& c = conn(which);
    if (!c) {
      continue;
    }
    if (c->peer_closed) {
      continue;
    }
    if (!c->out.flush(c->stream)) {
      c->peer_closed = true;
    } else if (c->out.empty()) {
      half_close(*c);
    }
  }

  const auto deadline =
      m_shutdown_deadline.value_or(std::chrono::steady_clock::now() + m_cfg.drain_timeout);
  auto open = [this] { return (m_md && !m_md->peer_closed) || (m_oe && !m_oe->peer_closed); };
  while (open()) {
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
        deadline - std::chrono::steady_clock::now());
    if (left.count() <= 0) {
      break;
    }
    auto ready = m_loop.wait(static_cast<int>(left.count()));
    if (!ready) {
      break;
    }
    for (const auto& r : *ready) {
      if (r.token != kMd && r.token != kOe) {
        continue;
      }
      auto& c = conn(static_cast<Token>(r.token));
      if (!c || c->peer_closed) {
        continue;
      }
      if (r.writable) {
        if (!c->out.flush(c->stream)) {
          c->peer_closed = true;
          continue;
        }
        if (c->out.empty()) {
          half_close(*c);
          if (!m_loop.modify(c->stream.native_handle(), r.token, false)) {
            c->peer_closed = true;  // can't manage it any more: give up on it
          }
        }
      }
      if (r.readable) {
        std::array<std::byte, 4096> scratch{};
        auto n = c->stream.recv_some(scratch);
        if (!n && n.error().kind != net::NetErrorKind::WouldBlock) {
          c->peer_closed = true;  // PeerClosed (clean) or an error: either way, done
        }
      }
    }
  }

  for (const Token which : {kMd, kOe}) {
    if (auto& c = conn(which)) {
      m_loop.remove(c->stream.native_handle());
      c.reset();  // closes the socket
    }
  }
}

}  // namespace slipstream::server
