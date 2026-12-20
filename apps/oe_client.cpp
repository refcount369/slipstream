// slipstream_oe_client: replays the CSV's trades to the server and prints its replies.

#include <cstdio>
#include <exception>
#include <print>
#include <span>
#include <string_view>
#include <vector>

#include "clients/config.hpp"
#include "clients/oe_client.hpp"
#include "replay/csv.hpp"

namespace {

int run(int argc, char** argv) {
  using namespace slipstream;

  const std::vector<std::string_view> args(argv + 1, argv + argc);
  if (args.empty() || args[0] == "--help" || args[0] == "-h") {
    std::println("{}", clients::client_usage("slipstream_oe_client", clients::kDefaultOePort));
    return args.empty() ? 2 : 0;
  }

  const auto cfg = clients::parse_client_args(args, clients::kDefaultOePort);
  if (!cfg) {
    std::println(stderr, "error: {}\n\n{}", cfg.error(),
                 clients::client_usage("slipstream_oe_client", clients::kDefaultOePort));
    return 2;
  }

  const auto events = replay::load_csv(cfg->csv);
  if (!events) {
    std::println(stderr, "error: {}: {}", cfg->csv.string(), replay::describe(events.error()));
    return 1;
  }

  const auto stats = clients::run_oe_client(*cfg, *events);
  if (!stats) {
    std::println(stderr, "error: {}", stats.error());
    return 1;
  }
  std::println(
      "oe client: {} trades sent, {} accepted, {} rejected, {} heartbeats, {} session "
      "controls{}",
      stats->trades_sent, stats->accepted, stats->rejected, stats->heartbeats,
      stats->session_controls, stats->closed_by_server ? ", server closed the connection" : "");
  if (stats->unexpected > 0) {
    std::println(stderr, "warning: server sent {} quote/trade messages on the OE connection",
                 stats->unexpected);
  }
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  // Anything thrown (e.g. bad_alloc while loading the CSV) is reported instead
  // of reaching std::terminate. fputs, not println: it can't throw again.
  try {
    return run(argc, argv);
  } catch (const std::exception& e) {
    std::fputs("fatal: ", stderr);
    std::fputs(e.what(), stderr);
    std::fputs("\n", stderr);
  } catch (...) {
    std::fputs("fatal: unknown exception\n", stderr);
  }
  return 1;
}
