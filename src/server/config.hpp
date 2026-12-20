#pragma once

// slipstream command line (spec section 2.1). Every fractional flag is parsed
// straight to fixed point: no floats, so 0.15 is exactly 1500 bps.

#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "codec/symbol.hpp"

namespace slipstream::server {

struct ServerConfig {
  codec::Symbol symbol;
  std::uint32_t max_quantity = 0;
  std::uint32_t participation_cap_bps = 0;  // --participation-cap 0.15 -> 1500 (of 10'000)
  std::uint64_t vwap_window_ms = 0;
  std::uint32_t band_centibps = 0;          // --band-bps 25.5 -> 2550 (hundredths of a bp)
  std::string md_host = "127.0.0.1";
  std::uint16_t md_port = 14200;
  std::string oe_host = "127.0.0.1";
  std::uint16_t oe_port = 14300;
  std::optional<std::filesystem::path> event_log;  // CSV, one line per processed event
  std::chrono::milliseconds drain_timeout{2000};   // teardown: wait this long for clients to close
};

[[nodiscard]] std::expected<ServerConfig, std::string> parse_server_args(
    std::span<const std::string_view> args);

[[nodiscard]] std::string server_usage();

}  // namespace slipstream::server
