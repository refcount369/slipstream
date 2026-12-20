#include "server/config.hpp"

#include <charconv>
#include <format>
#include <limits>

#include "core/decimal.hpp"

namespace slipstream::server {

namespace {

template <class T>
std::expected<T, std::string> parse_integer(std::string_view flag, std::string_view value) {
  T out{};
  const auto [ptr, ec] = std::from_chars(value.data(), value.data() + value.size(), out);
  if (ec != std::errc{} || ptr != value.data() + value.size()) {
    return std::unexpected{std::format("{}: '{}' is not a valid number", flag, value)};
  }
  return out;
}

}  // namespace

std::expected<ServerConfig, std::string> parse_server_args(std::span<const std::string_view> args) {
  ServerConfig cfg;
  bool have_symbol = false;
  bool have_max_qty = false;
  bool have_cap = false;
  bool have_window = false;
  bool have_band = false;

  for (std::size_t i = 0; i < args.size(); ++i) {
    const std::string_view flag = args[i];
    if (i + 1 >= args.size()) {
      return std::unexpected{std::format("{}: missing value", flag)};
    }
    const std::string_view value = args[++i];

    if (flag == "--symbol") {
      const auto sym = codec::Symbol::from_string(value);
      if (!sym) {
        return std::unexpected{std::format("--symbol: '{}' is not a valid symbol", value)};
      }
      cfg.symbol = *sym;
      have_symbol = true;
    } else if (flag == "--max-quantity") {
      auto q = parse_integer<std::uint32_t>(flag, value);
      if (!q || *q == 0) {
        return std::unexpected{std::string{"--max-quantity: must be a positive integer"}};
      }
      cfg.max_quantity = *q;
      have_max_qty = true;
    } else if (flag == "--participation-cap") {
      // a fraction in [0, 1] with up to 4 decimals -> basis points of 10'000
      const auto cap = core::parse_decimal(value, 4);
      if (!cap || *cap < 0 || *cap > 10'000) {
        return std::unexpected{std::format(
            "--participation-cap: '{}' must be a fraction in [0, 1] with at most 4 decimals", value)};
      }
      cfg.participation_cap_bps = static_cast<std::uint32_t>(*cap);
      have_cap = true;
    } else if (flag == "--vwap-window-ms") {
      auto ms = parse_integer<std::uint64_t>(flag, value);
      // upper bound keeps window_ns (x10^6) far from overflow: 24 h
      if (!ms || *ms == 0 || *ms > 86'400'000) {
        return std::unexpected{std::string{"--vwap-window-ms: must be 1 to 86400000"}};
      }
      cfg.vwap_window_ms = *ms;
      have_window = true;
    } else if (flag == "--band-bps") {
      // basis points with up to 2 decimals -> hundredths of a basis point
      const auto band = core::parse_decimal(value, 2);
      if (!band || *band < 0 || *band > std::numeric_limits<std::uint32_t>::max()) {
        return std::unexpected{std::format(
            "--band-bps: '{}' must be a non-negative number with at most 2 decimals", value)};
      }
      cfg.band_centibps = static_cast<std::uint32_t>(*band);
      have_band = true;
    } else if (flag == "--md-host") {
      cfg.md_host = value;
    } else if (flag == "--md-port") {
      auto p = parse_integer<std::uint16_t>(flag, value);
      if (!p) {
        return std::unexpected{p.error()};
      }
      cfg.md_port = *p;
    } else if (flag == "--oe-host") {
      cfg.oe_host = value;
    } else if (flag == "--oe-port") {
      auto p = parse_integer<std::uint16_t>(flag, value);
      if (!p) {
        return std::unexpected{p.error()};
      }
      cfg.oe_port = *p;
    } else if (flag == "--transport") {
      if (value != "tcp") {
        return std::unexpected{
            std::format("--transport: '{}' is not available yet; only tcp (grpc and "
                        "udp-multicast arrive in M4)",
                        value)};
      }
    } else if (flag == "--event-log") {
      cfg.event_log = value;
    } else if (flag == "--drain-ms") {
      auto ms = parse_integer<std::uint32_t>(flag, value);
      if (!ms) {
        return std::unexpected{ms.error()};
      }
      cfg.drain_timeout = std::chrono::milliseconds{*ms};
    } else {
      return std::unexpected{std::format("unknown option {}", flag)};
    }
  }

  if (!have_symbol || !have_max_qty || !have_cap || !have_window || !have_band) {
    return std::unexpected{std::string{
        "required: --symbol, --max-quantity, --participation-cap, --vwap-window-ms, --band-bps"}};
  }
  return cfg;
}

std::string server_usage() {
  return "usage: slipstream --symbol SYM --max-quantity N --participation-cap FRACTION\n"
         "                  --vwap-window-ms MS --band-bps BPS [options]\n"
         "  --md-host HOST --md-port PORT   market-data listener (default 127.0.0.1:14200)\n"
         "  --oe-host HOST --oe-port PORT   order-entry listener (default 127.0.0.1:14300)\n"
         "  --transport tcp                 (grpc / udp-multicast: M4)\n"
         "  --event-log FILE                CSV log of every processed event\n"
         "  --drain-ms MS                   at session end, wait this long for clients to "
         "close (default 2000)\n"
         "operator commands on stdin: HALT, OPEN, CLOSE";
}

}  // namespace slipstream::server
