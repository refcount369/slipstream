#include "clients/config.hpp"

#include <charconv>
#include <format>
#include <limits>

namespace slipstream::clients {

namespace {

template <class T>
std::expected<T, std::string> parse_number(std::string_view flag, std::string_view value) {
  T out{};
  const auto [ptr, ec] = std::from_chars(value.data(), value.data() + value.size(), out);
  if (ec != std::errc{} || ptr != value.data() + value.size()) {
    return std::unexpected{std::format("{}: '{}' is not a valid number", flag, value)};
  }
  return out;
}

}  // namespace

std::expected<ClientConfig, std::string> parse_client_args(std::span<const std::string_view> args,
                                                           std::uint16_t default_port) {
  ClientConfig cfg;
  cfg.port = default_port;

  for (std::size_t i = 0; i < args.size(); ++i) {
    const std::string_view flag = args[i];
    if (flag == "--quiet") {
      cfg.quiet = true;
      continue;
    }
    if (i + 1 >= args.size()) {
      return std::unexpected{std::format("{}: missing value", flag)};
    }
    const std::string_view value = args[++i];

    if (flag == "--host") {
      cfg.host = value;
    } else if (flag == "--port") {
      auto p = parse_number<std::uint16_t>(flag, value);
      if (!p) {
        return std::unexpected{p.error()};
      }
      cfg.port = *p;
    } else if (flag == "--csv") {
      cfg.csv = value;
    } else if (flag == "--speed") {
      auto s = parse_number<std::uint32_t>(flag, value);
      if (!s) {
        return std::unexpected{s.error()};
      }
      cfg.speed = *s;
    } else if (flag == "--symbol") {
      cfg.symbol = codec::Symbol::from_string(value);
      if (!cfg.symbol) {
        return std::unexpected{std::format("--symbol: '{}' is not a valid symbol", value)};
      }
    } else if (flag == "--connect-retries") {
      auto n = parse_number<int>(flag, value);
      if (!n || *n < 1) {
        return std::unexpected{std::format("{}: must be a positive number", flag)};
      }
      cfg.retry.max_attempts = *n;
    } else if (flag == "--drain-ms") {
      auto ms = parse_number<std::uint32_t>(flag, value);
      if (!ms) {
        return std::unexpected{ms.error()};
      }
      cfg.drain_timeout = std::chrono::milliseconds{*ms};
    } else if (flag == "--heartbeat-ms") {
      auto ms = parse_number <std::uint32_t>(flag, value);
      if (!ms) {
        return std::unexpected{ms.error()};
      }
      cfg.heartbeat_interval = std::chrono::milliseconds{*ms};
    } else {
      return std::unexpected{std::format("unknown option {}", flag)};
    }
  }

  if (cfg.csv.empty()) {
    return std::unexpected{std::string{"--csv is required"}};
  }
  return cfg;
}

std::string client_usage(std::string_view program, std::uint16_t default_port) {
  return std::format(
      "usage: {} --csv FILE [options]\n"
      "  --host HOST       server address (default 127.0.0.1)\n"
      "  --port PORT       server port (default {})\n"
      "  --speed N         replay N x faster than recorded; 0 = no waiting (default 1)\n"
      "  --symbol SYM      send only this symbol (default: all)\n"
      "  --drain-ms MS     after the last row, wait this long for the server to close (default 2000)\n"
      "  --heartbeat-ms MS  send a heartbeat this often while waiting; 0 = never (default 10)\n"
      "  --connect-retries N  connection attempts while the server starts (default 50)\n"
      "  --quiet           don't print each message received",
      program, default_port);
}

}  // namespace slipstream::clients
