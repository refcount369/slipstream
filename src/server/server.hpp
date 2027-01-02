#pragma once

// The slipstream server: one thread, one epoll loop over
//   - the MD and OE listening sockets (clients may connect in either order),
//   - the two client connections, once accepted,
//   - an operator control input (stdin in the real program).
//
// M2 scope: keep the L1 book and the rolling quote VWAP for one symbol, log
// every processed event, and print a report when the session ends. Trades are
// received, advance the feed clock, run eviction, and are logged; deciding on
// them (NewOrder replies) is M3.

#include <array>
#include <chrono>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string>

#include "codec/frame_parser.hpp"
#include "engine/feed_clock.hpp"
#include "engine/l1_book.hpp"
#include "engine/stream_merge.hpp"
#include "engine/vwap_window.hpp"
#include "net/out_buffer.hpp"
#include "net/tcp.hpp"
#include "server/config.hpp"
#include "server/event_log.hpp"
#include "server/event_loop.hpp"
#include "server/report.hpp"

namespace slipstream::server {

class Server {
public:
  // 128x the busiest 30 s window in the sample feed (32 quotes); see README.
  static constexpr std::size_t kWindowCapacity = 4096;
  static constexpr std::size_t kOutBufferBytes = std::size_t{64} * 1024;

  // Binds both listeners. control_fd: operator command input (-1 for none).
  // Heap-allocated once at startup: the object holds the window and buffers.
  [[nodiscard]] static std::expected<std::unique_ptr<Server>, std::string> create(
      const ServerConfig& cfg, int control_fd);

  [[nodiscard]] std::uint16_t md_port() const noexcept { return m_md_port; }
  [[nodiscard]] std::uint16_t oe_port() const noexcept { return m_oe_port; }

  // Runs until the session ends, then tears down and returns the report.
  [[nodiscard]] SessionReport run();

  Server(const Server&) = delete;
  Server& operator=(const Server&) = delete;
  Server(Server&&) = delete;
  Server& operator=(Server&&) = delete;
  ~Server() = default;

private:
  struct Connection {
    explicit Connection(net::TcpStream s) noexcept : stream(std::move(s)) {}
    net::TcpStream stream;
    codec::FrameParser parser;
    net::OutBuffer<kOutBufferBytes> out;
    bool want_write = false;   // registered for EPOLLOUT
    bool want_read = true;    // false while this stream's slot is full
    bool peer_closed = false;  // the client sent FIN
  };

  enum Token : std::uint8_t { kMdListener = 1, kOeListener, kMd, kOe, kControl };

  Server(const ServerConfig& cfg, EventLoop loop, net::TcpListener md, net::TcpListener oe,
         std::optional<EventLog> log, int control_fd);

  void on_ready(const EventLoop::Ready& r);
  void accept_client(Token listener);
  void read_client(Token which);
  void fill_slot(Token which);
  void release_ready();
  void update_reading(Token which);
  void flush_client(Token which);
  void read_control();
  void handle_command(std::string_view cmd);

  void on_quote(const codec::Quote& q, bool late);
  void on_trade(const codec::Trade& t, bool late);
  void send_to_oe(const codec::SessionControl& msg);

  void end(EndReason reason, std::string detail = {});
  void drain();
  void close_all();
  [[nodiscard]] LogState log_state(std::size_t evicted, bool late) noexcept;  // also assigns the next seq
  [[nodiscard]] std::optional<Connection>& conn(Token which) noexcept {
    return which == kMd ? m_md : m_oe;
  }

  ServerConfig m_cfg;
  EventLoop m_loop;
  std::optional<net::TcpListener> m_md_listener;
  std::optional<net::TcpListener> m_oe_listener;
  std::uint16_t m_md_port = 0;
  std::uint16_t m_oe_port = 0;
  std::optional<Connection> m_md;
  std::optional<Connection> m_oe;
  int m_control_fd = -1;
  std::array<char, 256> m_cmd{};
  std::size_t m_cmd_len = 0;

  engine::StreamMerge m_merge;
  engine::L1Book m_book;
  engine::VwapWindow<kWindowCapacity> m_window;
  engine::FeedClock m_clock;
  bool m_halted = false;  // HALT: M3 rejects new orders while set

  std::optional<EventLog> m_log;
  std::uint64_t m_seq = 0;
  std::uint64_t m_rx_ns = 0;  // receive time of the batch being processed
  std::chrono::steady_clock::time_point m_start;

  // Running: normal operation.
  // Draining: a clean end (both clients finished, or operator CLOSE). No new
  //   clients or commands, but messages already sent are still processed.
  // Stopping: an error end (fail closed). Nothing more is processed.
  enum class State : std::uint8_t { Running, Draining, Stopping };

  SessionReport m_report;
  State m_state = State::Running;
  // one deadline for the whole shutdown (drain + final close), set when it starts
  std::optional<std::chrono::steady_clock::time_point> m_shutdown_deadline;
};

}  // namespace slipstream::server
