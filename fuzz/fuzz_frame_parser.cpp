// libFuzzer target: random bytes, fed in random-sized chunks.
//
// Checks: the parser never crashes or reads out of bounds (ASan/UBSan), and
// every message that decodes re-encodes to exactly the bytes it came from.
// The second property holds because decode rejects every non-canonical value.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <span>

#include "codec/codec.hpp"
#include "codec/frame_parser.hpp"

using namespace slipstream::codec;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size == 0) {
    return 0;
  }
  // first byte picks the chunk size, so the fuzzer also explores recv() splits
  const std::size_t chunk = static_cast<std::size_t>(data[0] % 64) + 1;
  auto input = std::as_bytes(std::span{data + 1, size - 1});

  FrameParser parser;
  std::size_t pos = 0;
  while (pos < input.size()) {
    const std::size_t n = std::min(chunk, input.size() - pos);
    pos += parser.feed(input.subspan(pos, n));

    while (true) {
      auto frame = parser.next();
      if (!frame) {
        return 0;  // sticky error: a real server would drop the connection
      }
      if (!*frame) {
        break;  // need more bytes
      }
      const Frame f = **frame;
      auto check = [&](const auto& msg) {
        std::array<std::byte, header::kSize + kMaxBodySize> out{};
        auto written = encode(msg, out);
        if (!written || std::memcmp(out.data() + header::kSize, f.body.data(), f.body.size()) != 0) {
          std::abort();  // decoded message didn't re-encode to the same bytes
        }
      };
      (void)dispatch(f, check);
    }
  }
  return 0;
}
