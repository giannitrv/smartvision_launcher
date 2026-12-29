#include "can_bus.h"
#include <cerrno>
#include <chrono>
#include <cstring>
#include <iostream>
#include <linux/can.h>
#include <linux/can/error.h>
#include <linux/can/raw.h>
#include <net/if.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

CanBus::CanBus() = default;

// C++: RAII: the destructor always closes the socket
CanBus::~CanBus() { Close(); }

int CanBus::Open(const std::string &name) {
  Close();
  interfaceName = name;
  // Non-blocking: Receive() waits with poll(), Flush() reads until empty
  socket_fd = socket(PF_CAN, SOCK_RAW | SOCK_NONBLOCK, CAN_RAW);
  if (socket_fd < 0) {
    std::cerr << "[CAN BUS] Socket creation failed: " << std::strerror(errno) << '\n';
    return -1;
  }

  ifreq interface_request{};
  std::strncpy(interface_request.ifr_name, name.c_str(), IFNAMSIZ - 1);

  if (ioctl(socket_fd, SIOCGIFINDEX, &interface_request) < 0) {
    std::cerr << "[CAN BUS] Interface lookup (" << name
              << ") failed: " << std::strerror(errno) << '\n';
    Close();
    return -1;
  }
  // Saved now: ifr_ifindex, ifr_flags and ifr_mtu share the same union
  const int ifindex = interface_request.ifr_ifindex;
  // bind() succeeds on an interface that is down, but every write would fail
  // (ENETDOWN): report it as an open failure so the owner retries later
  if (ioctl(socket_fd, SIOCGIFFLAGS, &interface_request) == 0 &&
      !(interface_request.ifr_flags & IFF_UP)) {
    std::cerr << "[CAN BUS] Interface " << name << " is down\n";
    Close();
    return -1;
  }
  // A classic CAN interface has MTU 16 (CAN_MTU) and refuses CAN FD frames
  if (ioctl(socket_fd, SIOCGIFMTU, &interface_request) < 0 ||
      interface_request.ifr_mtu != CANFD_MTU) {
    std::cerr << "[CAN BUS] Interface " << name << " is not configured for CAN FD"
              << " (ip link set " << name << " type can ... dbitrate ... fd on)\n";
    Close();
    return -1;
  }

  // Receive (and send) CAN FD frames, not only the classic ones
  const int enableFd = 1;
  if (setsockopt(socket_fd, SOL_CAN_RAW, CAN_RAW_FD_FRAMES, &enableFd, sizeof(enableFd)) < 0) {
    std::cerr << "[CAN BUS] CAN FD not supported by the socket: " << std::strerror(errno)
              << '\n';
    Close();
    return -1;
  }

  // Receive only standard data frames: no extended (29-bit) or remote frames
  can_filter filter{};
  filter.can_id = 0;
  filter.can_mask = CAN_EFF_FLAG | CAN_RTR_FLAG;
  // Error frames: controller state changes and bus-off / restart
  can_err_mask_t errMask = CAN_ERR_CRTL | CAN_ERR_BUSOFF | CAN_ERR_RESTARTED;
  if (setsockopt(socket_fd, SOL_CAN_RAW, CAN_RAW_FILTER, &filter, sizeof(filter)) < 0 ||
      setsockopt(socket_fd, SOL_CAN_RAW, CAN_RAW_ERR_FILTER, &errMask, sizeof(errMask)) < 0) {
    std::cerr << "[CAN BUS] WARNING: could not set the receive filters: "
              << std::strerror(errno) << '\n';
  }

  sockaddr_can address{};
  address.can_family = AF_CAN;
  address.can_ifindex = ifindex;

  // C++: reinterpret_cast: the socket API takes the generic sockaddr type
  if (bind(socket_fd, reinterpret_cast<sockaddr *>(&address), sizeof(address)) < 0) {
    std::cerr << "[CAN BUS] Bind failed: " << std::strerror(errno) << '\n';
    Close();
    return -1;
  }

  failed = false;
  busState = BusState::ACTIVE;
  txErrorLog.reset();
  rxErrorLog.reset();
  std::cout << "[CAN BUS] Socket successfully bound to " << name << " (CAN FD)\n";
  return 0;
}

void CanBus::Close() {
  if (socket_fd >= 0) {
    close(socket_fd);
    socket_fd = -1;
  }
}

bool CanBus::isFatalErrno(int err) {
  return err == ENETDOWN || err == ENODEV || err == ENXIO || err == EBADF;
}

size_t CanBus::fdLength(size_t length) {
  static const size_t validLengths[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 12, 16, 20, 24, 32, 48, 64};
  for (size_t valid : validLengths) {
    if (valid >= length) {
      return valid;
    }
  }
  return CANFD_MAX_DLEN;
}

bool CanBus::Send(uint16_t canId, const uint8_t *data, size_t length) {
  if (socket_fd < 0 || failed) {
    return false;
  }
  if (length > CANFD_MAX_DLEN) {
    std::cerr << "[CAN BUS] Frame too long for CAN ID 0x" << std::hex << canId << std::dec
              << ": " << length << " bytes\n";
    return false;
  }
  // C++: {} zero-fills the frame: the padding bytes are 0
  canfd_frame frame{};
  frame.can_id = canId & CAN_SFF_MASK;
  frame.len = static_cast<uint8_t>(fdLength(length));
  frame.flags = CANFD_BRS;
  if (length > 0) {
    std::memcpy(frame.data, data, length);
  }

  ssize_t written = write(socket_fd, &frame, sizeof(frame));
  if (written != sizeof(frame)) {
    const int err = errno;
    // ENOBUFS: tx queue full, e.g. no node acknowledges the frames.
    // Transient: logged at most every 5 s.
    if (txErrorLog.shouldLog()) {
      std::cerr << "[CAN BUS] Write failed for CAN ID 0x" << std::hex << canId
                << std::dec << ": " << std::strerror(err) << " ("
                << txErrorLog.suppressed() << " more not logged)\n";
    }
    if (isFatalErrno(err)) {
      failed = true;
    }
    return false;
  }
  return true;
}

CanBus::ReadResult CanBus::readOne(CanFrame &frame) {
  if (socket_fd < 0 || failed) {
    return ReadResult::ERROR;
  }
  // A classic frame (CAN_MTU bytes) has the same layout as the beginning of a
  // CAN FD frame: both are read into a canfd_frame
  canfd_frame rx_frame{};
  ssize_t received = read(socket_fd, &rx_frame, sizeof(rx_frame));
  if (received < 0) {
    const int err = errno;
    if (err == EINTR) {
      return ReadResult::SKIPPED;
    }
    if (err == EAGAIN || err == EWOULDBLOCK) {
      return ReadResult::EMPTY;
    }
    if (rxErrorLog.shouldLog()) {
      std::cerr << "[CAN BUS] Read error: " << std::strerror(err) << '\n';
    }
    if (isFatalErrno(err)) {
      failed = true;
    }
    return ReadResult::ERROR;
  }
  if (received != CAN_MTU && received != CANFD_MTU) {
    return ReadResult::SKIPPED;
  }
  if (rx_frame.can_id & CAN_ERR_FLAG) {
    handleErrorFrame(rx_frame.can_id, rx_frame.data);
    return ReadResult::SKIPPED;
  }
  // Defensive: the filter already drops them
  if (rx_frame.can_id & (CAN_EFF_FLAG | CAN_RTR_FLAG)) {
    return ReadResult::SKIPPED;
  }

  frame.canId = static_cast<uint16_t>(rx_frame.can_id & CAN_SFF_MASK);
  frame.length = rx_frame.len > CANFD_MAX_DLEN ? CANFD_MAX_DLEN : rx_frame.len;
  frame.data.fill(0);
  std::memcpy(frame.data.data(), rx_frame.data, frame.length);
  return ReadResult::FRAME;
}

bool CanBus::Receive(CanFrame &frame, unsigned timeoutMs) {
  using Clock = std::chrono::steady_clock;
  const Clock::time_point deadline = Clock::now() + std::chrono::milliseconds(timeoutMs);

  while (true) {
    switch (readOne(frame)) {
    case ReadResult::FRAME:
      return true;
    case ReadResult::ERROR:
      return false;
    case ReadResult::SKIPPED:
      continue;
    case ReadResult::EMPTY:
      break;
    }

    // Nothing to read: wait for the socket until the deadline
    const auto remaining =
        std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now());
    if (remaining.count() <= 0) {
      return false;
    }
    pollfd waitFd{};
    waitFd.fd = socket_fd;
    waitFd.events = POLLIN;
    const int ready = poll(&waitFd, 1, static_cast<int>(remaining.count()));
    if (ready < 0 && errno != EINTR) {
      std::cerr << "[CAN BUS] poll failed: " << std::strerror(errno) << '\n';
      return false;
    }
    if (ready == 0) {
      return false; // timeout
    }
    // Readable (or interrupted): read again
  }
}

void CanBus::Flush() {
  CanFrame discarded;
  while (true) {
    const ReadResult result = readOne(discarded);
    if (result == ReadResult::EMPTY || result == ReadResult::ERROR) {
      return;
    }
  }
}

void CanBus::handleErrorFrame(uint32_t canId, const uint8_t *data) {
  if (canId & CAN_ERR_BUSOFF) {
    // The kernel restarts the controller only if the interface is configured
    // with "restart-ms" (ip link set can0 type can restart-ms 100)
    setBusState(BusState::BUS_OFF);
    return;
  }
  if (canId & CAN_ERR_RESTARTED) {
    setBusState(BusState::ACTIVE);
    return;
  }
  if (canId & CAN_ERR_CRTL) {
    const uint8_t ctrl = data[1];
    if (ctrl & (CAN_ERR_CRTL_RX_PASSIVE | CAN_ERR_CRTL_TX_PASSIVE)) {
      setBusState(BusState::PASSIVE);
    } else if (ctrl & (CAN_ERR_CRTL_RX_WARNING | CAN_ERR_CRTL_TX_WARNING)) {
      setBusState(BusState::WARNING);
    }
#ifdef CAN_ERR_CRTL_ACTIVE
    else if (ctrl & CAN_ERR_CRTL_ACTIVE) {
      setBusState(BusState::ACTIVE);
    }
#endif
  }
}

void CanBus::setBusState(BusState state) {
  if (state == busState) {
    return;
  }
  std::cerr << "[CAN BUS] " << interfaceName << " state: "
            << BusStateToString(busState) << " -> " << BusStateToString(state)
            << '\n';
  busState = state;
}

const char *CanBus::BusStateToString(BusState state) {
  switch (state) {
  case BusState::ACTIVE:
    return "ERROR_ACTIVE";
  case BusState::WARNING:
    return "ERROR_WARNING";
  case BusState::PASSIVE:
    return "ERROR_PASSIVE";
  case BusState::BUS_OFF:
    return "BUS_OFF";
  default:
    return "UNKNOWN";
  }
}
