#pragma once

// Command-line configuration shared by the MD and OE clients.

#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "codec/symbol.hpp"
#include "net/tcp.hpp"

namespace slipstream::clients {

inline constexpr std::uint16_t kDefaultMdPort = 14200;
inline constexpr std::uint16_t kDefaultOePort = 14300;

struct ClientConfig {
  std::string host = "127.0.0.1";
  std::uint16_t port = 0;
  std::filesystem::path csv;
  std::uint32_t speed = 1;                  // 1 = real time, N = N x faster, 0 = no waiting
  std::optional<codec::Symbol> symbol;      // send only this symbol; default: every row
  bool quiet = false;                       // don't print each order
  std::chrono::milliseconds drain_timeout{2000};  // wait this long for the server to close
  std::chrono::milliseconds heartbeat_interval{10}; // 0 = none
  net::RetryPolicy retry{};                 // connect retries while the server starts
};

// args excludes the program name. Returns an error message on bad input.
[[nodiscard]] std::expected<ClientConfig, std::string> parse_client_args(
    std::span<const std::string_view> args, std::uint16_t default_port);

[[nodiscard]] std::string client_usage(std::string_view program, std::uint16_t default_port);

}  // namespace slipstream::clients
