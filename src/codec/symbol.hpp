#pragma once

// Instrument symbol as it sits on the wire: char[12], ASCII, NUL-padded,
// not NUL-terminated when all 12 characters are used.

#include <array>
#include <cstddef>
#include <optional>
#include <string_view>

namespace slipstream::codec {

struct Symbol {
  static constexpr std::size_t kSize = 12;

  std::array<char, kSize> bytes{};

  // nullopt if s is empty, longer than 12, or not printable ASCII
  [[nodiscard]] static constexpr std::optional<Symbol> from_string(std::string_view s) noexcept {
    if (s.empty() || s.size() > kSize) {
      return std::nullopt;
    }
    Symbol sym;
    for (std::size_t i = 0; i < s.size(); ++i) {
      if (!printable(s[i])) {
        return std::nullopt;
      }
      sym.bytes[i] = s[i];
    }
    return sym;
  }

  // the only byte patterns the decoder accepts: 1..12 printable characters,
  // then nothing but NULs. Anything else means a corrupt or misframed stream.
  [[nodiscard]] constexpr bool canonical() const noexcept {
    std::size_t len = 0;
    while (len < kSize && bytes[len] != '\0') {
      if (!printable(bytes[len])) {
        return false;
      }
      ++len;
    }
    if (len == 0) {
      return false;
    }
    for (std::size_t i = len; i < kSize; ++i) {
      if (bytes[i] != '\0') {
        return false;
      }
    }
    return true;
  }

  [[nodiscard]] constexpr std::string_view view() const noexcept {
    std::size_t len = 0;
    while (len < kSize && bytes[len] != '\0') {
      ++len;
    }
    return {bytes.data(), len};
  }

  constexpr bool operator==(const Symbol&) const noexcept = default;

private:
  static constexpr bool printable(char c) noexcept { return c >= '!' && c <= '~'; }
};

static_assert(sizeof(Symbol) == Symbol::kSize, "Symbol is copied to the wire as raw bytes");

}  // namespace slipstream::codec
