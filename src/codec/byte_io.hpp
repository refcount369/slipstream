#pragma once

// Raw little-endian load/store of a fixed-width value at a byte offset.

#include <bit>
#include <cassert>
#include <cstddef>
#include <cstring>
#include <span>
#include <type_traits>

namespace slipstream::codec {

// The protocol is little-endian, and so are both targets (x86-64, Apple ARM).
// If that ever changes, these two functions are the only place that needs a byteswap.
static_assert(std::endian::native == std::endian::little, "wire format is little-endian");

// memcpy, not reinterpret_cast: a receive buffer has no alignment guarantee, and
// casting it to T* is strict-aliasing UB. Compilers lower a fixed-size memcpy to one mov.
template <class T>
  requires std::is_trivially_copyable_v<T>
void store_le(std::span<std::byte> buf, std::size_t offset, const T& value) noexcept {
  assert(offset + sizeof(T) <= buf.size());
  std::memcpy(buf.data() + offset, &value, sizeof(T));
}

template <class T>
  requires std::is_trivially_copyable_v<T>
[[nodiscard]] T load_le(std::span<const std::byte> buf, std::size_t offset) noexcept {
  assert(offset + sizeof(T) <= buf.size());
  T value;
  std::memcpy(&value, buf.data() + offset, sizeof(T));
  return value;
}

}  // namespace slipstream::codec
