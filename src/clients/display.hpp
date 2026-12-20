#pragma once

// Human-readable formatting for client console output. Allocates: display only.

#include <cstdint>
#include <string>

#include "codec/messages.hpp"

namespace slipstream::clients {

// 342200 -> "34.2200". Integer math only: the fixed-point value never
// passes through a double.
[[nodiscard]] std::string format_px(std::int64_t px);

// ns since midnight -> "09:30:00.003"; larger values are printed raw
[[nodiscard]] std::string format_ts(std::uint64_t ts_ns);

[[nodiscard]] std::string describe(const codec::NewOrder& o);
[[nodiscard]] std::string describe(const codec::Heartbeat& h);
[[nodiscard]] std::string describe(const codec::SessionControl& s);
[[nodiscard]] std::string describe(const codec::ExecReport& r);

}  // namespace slipstream::clients
