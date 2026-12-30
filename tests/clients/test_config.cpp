#include <gtest/gtest.h>

#include <string_view>
#include <vector>

#include "clients/config.hpp"

using namespace slipstream::clients;

namespace {
auto parse(std::vector<std::string_view> args) { return parse_client_args(args, 14200); }
}  // namespace

TEST(ClientConfig, ParsesAllOptions) {
  auto cfg = parse({"--csv", "x.csv", "--host", "localhost", "--port", "9000", "--speed", "0",
                    "--symbol", "SYNTH4", "--drain-ms", "50", "--heartbeat-ms", "25", "--quiet"});
  ASSERT_TRUE(cfg.has_value()) << cfg.error();
  EXPECT_EQ(cfg->csv, "x.csv");
  EXPECT_EQ(cfg->host, "localhost");
  EXPECT_EQ(cfg->port, 9000);
  EXPECT_EQ(cfg->speed, 0u);
  EXPECT_EQ(cfg->symbol->view(), "SYNTH4");
  EXPECT_EQ(cfg->drain_timeout.count(), 50);
  EXPECT_EQ(cfg->heartbeat_interval,count(), 25);
  EXPECT_TRUE(cfg->quiet);
}

TEST(ClientConfig, DefaultsPortAndRequiresCsv) {
  EXPECT_EQ(parse({"--csv", "x.csv"})->port, 14200);
  EXPECT_FALSE(parse({}).has_value());
}

TEST(ClientConfig, RejectsBadInput) {
  EXPECT_FALSE(parse({"--csv", "x.csv", "--port", "70000"}).has_value());
  EXPECT_FALSE(parse({"--csv", "x.csv", "--port", "12ab"}).has_value());
  EXPECT_FALSE(parse({"--csv", "x.csv", "--symbol", "WAY_TOO_LONG_SYMBOL"}).has_value());
  EXPECT_FALSE(parse({"--csv", "x.csv", "--bogus", "1"}).has_value());
  EXPECT_FALSE(parse({"--csv"}).has_value());
}
