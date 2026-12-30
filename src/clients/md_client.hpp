#pragma once

// Market-data client: replays the CSV's quotes to the server, paced to the
// recorded timestamps. Unidirectional: it doesn't act on anything it receives.

#include <cstdint>
#include <expected>
#include <span>
#include <string>

#include "clients/config.hpp"
#include "replay/csv.hpp"

namespace slipstream::clients {

struct MdStats {
  std::uint64_t quotes_sent = 0;
  std::uint64_t heartbeats_sent = 0;
  bool closed_by_server = false;  // the server hung up before we finished
};

// events: the whole file, quotes and trades. Trades are skipped here but the
// first row's timestamp is still the pacing origin, so both clients share it,
// and the client stays connected until the file's last timestamp so both
// clients finish together.
[[nodiscard]] std::expected<MdStats, std::string> run_md_client(
    const ClientConfig& cfg, std::span<const replay::Event> events);

}  // namespace slipstream::clients
