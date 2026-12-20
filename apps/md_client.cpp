// slipstream_md_client: replays the CSV's quotes to the server.

#include <cstdio>
#include <exception>
#include <print>
#include <span>
#include <string_view>
#include <vector>

#include "clients/config.hpp"
#include "clients/md_client.hpp"
#include "replay/csv.hpp"

namespace {

int run(int argc, char** argv) {
  using namespace slipstream;

  const std::vector<std::string_view> args(argv + 1, argv + argc);
  if (args.empty() || args[0] == "--help" || args[0] == "-h") {
    std::println("{}", clients::client_usage("slipstream_md_client", clients::kDefaultMdPort));
    return args.empty() ? 2 : 0;
  }

  const auto cfg = clients::parse_client_args(args, clients::kDefaultMdPort);
  if (!cfg) {
    std::println(stderr, "error: {}\n\n{}", cfg.error(),
                 clients::client_usage("slipstream_md_client", clients::kDefaultMdPort));
    return 2;
  }

  const auto events = replay::load_csv(cfg->csv);
  if (!events) {
    std::println(stderr, "error: {}: {}", cfg->csv.string(), replay::describe(events.error()));
    return 1;
  }

  const auto stats = clients::run_md_client(*cfg, *events);
  if (!stats) {
    std::println(stderr, "error: {}", stats.error());
    return 1;
  }
  std::println("md client: {} quotes sent{}", stats->quotes_sent,
               stats->closed_by_server ? ", server closed the connection" : "");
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
