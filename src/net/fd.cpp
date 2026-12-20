#include "net/fd.hpp"

#include <unistd.h>

namespace slipstream::net {

void Fd::reset(int fd) noexcept {
  if (m_fd >= 0 && m_fd != fd) {
    // Never retry close() on EINTR: Linux has already released the descriptor,
    // and a retry could close one another thread just opened.
    ::close(m_fd);
  }
  m_fd = fd;
}

}  // namespace slipstream::net
