#include "net/wait.hpp"

#include <poll.h>

#include <algorithm>
#include <cerrno>
#include <climits>

namespace slipstream::net {

std::expected<bool, NetError> wait_readable(const TcpStream& stream,
                                            std::chrono::steady_clock::time_point deadline) noexcept {
  using namespace std::chrono;
  while (true) {
    const auto remaining = duration_cast<milliseconds>(deadline - steady_clock::now()).count();
    const int timeout_ms = static_cast<int>(std::clamp<long long>(remaining, 0, INT_MAX));

    pollfd pfd{.fd = stream.native_handle(), .events = POLLIN, .revents = 0};
    const int rc = ::poll(&pfd, 1, timeout_ms);
    if (rc > 0) {
      // POLLHUP / POLLERR also count: the next recv() reports what happened
      return true;
    }
    if (rc == 0) {
      return false;
    }
    if (errno != EINTR) {
      return std::unexpected{NetError{NetErrorKind::Other, errno}};
    }
  }
}

}  // namespace slipstream::net
