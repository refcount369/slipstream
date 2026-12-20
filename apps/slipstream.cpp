// slipstream: the execution engine server.

#include <unistd.h>

#include <cstdio>
#include <exception>
#include <print>
#include <span>
#include <string_view>
#include <vector>

#include "server/config.hpp"
#include "server/report.hpp"
#include "server/server.hpp"

namespace {

int run(int argc, char** argv) {
  using namespace slipstream::server;

  const std::vector<std::string_view> args(argv + 1, argv + argc);
  if (args.empty() || args[0] == "--help" || args[0] == "-h") {
    std::println("{}", server_usage());
    return args.empty() ? 2 : 0;
  }

  const auto cfg = parse_server_args(args);
  if (!cfg) {
    std::println(stderr, "error: {}\n\n{}", cfg.error(), server_usage());
    return 2;
  }

  auto server = Server::create(*cfg, STDIN_FILENO);
  if (!server) {
    std::println(stderr, "error: {}", server.error());
    return 1;
  }
  std::println("slipstream {}: market data on {}:{}, order entry on {}:{}", cfg->symbol.view(),
               cfg->md_host, (*server)->md_port(), cfg->oe_host, (*server)->oe_port());

  const SessionReport report = (*server)->run();
  print_report(report, stdout);
  return is_clean(report.reason) ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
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
