#pragma once

// Order-entry client: replays the CSV's trades to the server, paced to the
// recorded timestamps, and prints every NewOrder, Heartbeat, SessionControl
// and ExecReport the server sends back.
//
// One thread, one poll() loop: it waits for "data from the server" and "next
// trade is due" at the same time, so a slow server never delays the replay
// and the replay never stops us reading.

#include <cstdint>
#include <expected>
#include <span>
#include <string>

#include "clients/config.hpp"
#include "replay/csv.hpp"

namespace slipstream::clients {

struct OeStats {
  std::uint64_t trades_sent = 0;
  std::uint64_t heartbeats_sent = 0;
  std::uint64_t accepted = 0;
  std::uint64_t rejected = 0;
  std::uint64_t heartbeats = 0;
  std::uint64_t session_controls = 0;
  std::uint64_t exec_reports = 0;
  std::uint64_t unexpected = 0;  // quotes or trades sent to us: a server bug
  bool closed_by_server = false;
};

[[nodiscard]] std::expected<OeStats, std::string> run_oe_client(
    const ClientConfig& cfg, std::span<const replay::Event> events);

}  // namespace slipstream::clients
