#include <gtest/gtest.h>

#include <string_view>
#include <vector>

#include "server/config.hpp"

using namespace slipstream::server;

namespace {
std::vector<std::string_view> required() {
  return {"--symbol", "SYNTH1", "--max-quantity", "500", "--participation-cap", "0.15",
          "--vwap-window-ms", "30000", "--band-bps", "25.5"};
}
auto parse(std::vector<std::string_view> args) { return parse_server_args(args); }
}  // namespace

TEST(ServerConfig, ParsesTheSpecExampleIntoFixedPoint) {
  auto args = required();
  for (std::string_view extra : {"--md-host", "127.0.0.1", "--md-port", "14200", "--oe-host",
                                 "127.0.0.1", "--oe-port", "14300", "--transport", "tcp"}) {
    args.push_back(extra);
  }
  auto cfg = parse(args);
  ASSERT_TRUE(cfg.has_value()) << cfg.error();
  EXPECT_EQ(cfg->symbol.view(), "SYNTH1");
  EXPECT_EQ(cfg->max_quantity, 500u);
  EXPECT_EQ(cfg->participation_cap_bps, 1500u);  // 0.15 exactly, no float
  EXPECT_EQ(cfg->vwap_window_ms, 30000u);
  EXPECT_EQ(cfg->band_centibps, 2550u);          // 25.5 bps exactly
  EXPECT_EQ(cfg->md_port, 14200);
  EXPECT_EQ(cfg->oe_port, 14300);
}

TEST(ServerConfig, RequiresTheDecisionParameters) {
  EXPECT_FALSE(parse({"--symbol", "SYNTH1"}).has_value());
}

TEST(ServerConfig, RejectsOutOfRangeAndOverPrecise) {
  auto with = [](std::string_view flag, std::string_view value) {
    auto args = required();
    args.push_back(flag);
    args.push_back(value);
    return parse(args);
  };
  EXPECT_FALSE(with("--participation-cap", "1.5").has_value());
  EXPECT_FALSE(with("--participation-cap", "0.15005").has_value());
  EXPECT_FALSE(with("--band-bps", "25.555").has_value());
  EXPECT_FALSE(with("--band-bps", "-1").has_value());
  EXPECT_FALSE(with("--vwap-window-ms", "0").has_value());
  EXPECT_FALSE(with("--max-quantity", "0").has_value());
  EXPECT_FALSE(with("--transport", "grpc").has_value());
  EXPECT_FALSE(with("--bogus", "1").has_value());
}
