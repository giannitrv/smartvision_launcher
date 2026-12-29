#ifndef CAN_BUS_H
#define CAN_BUS_H

#include "log_throttle.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

// One received CAN FD data frame (standard 11-bit id)
struct CanFrame {
  uint16_t canId{0};
  // Payload length in bytes: 0..8, 12, 16, 20, 24, 32, 48 or 64
  uint8_t length{0};
  std::array<uint8_t, 64> data{};
};

// Raw SocketCAN interface, CAN FD.
//
// Blocking use, made for request / response protocols such as the boot loader
// one: Send() a command, then Receive() with a timeout until the expected
// answer arrives. Flush() drops the frames left from an earlier exchange.
//
// The interface must be configured for CAN FD, e.g.:
//   ip link set can0 type can bitrate 1000000 dbitrate 2000000 fd on restart-ms 100
// Open() fails if it is not (MTU of a classic CAN interface).
//
// Every frame is sent as CAN FD with bit rate switch. Classic and FD frames
// are both received.
//
// Not thread-safe. Only standard (11-bit) data frames are returned. Error
// frames from the controller update BusState. A fatal socket error (interface
// down or removed) sets HasFailed(): the owner must Close() and Open() again.
class CanBus {
public:
  // Controller state, from the error frames
  enum class BusState { ACTIVE, WARNING, PASSIVE, BUS_OFF };

  CanBus();
  ~CanBus();

  // C++: non-copyable: two copies would close the same socket twice
  CanBus(const CanBus &) = delete;
  CanBus &operator=(const CanBus &) = delete;

  int Open(const std::string &interfaceName = "can0");
  void Close();
  bool IsOpen() const { return socket_fd >= 0; }
  // A fatal error occurred: the socket must be reopened
  bool HasFailed() const { return failed; }
  BusState GetBusState() const { return busState; }

  // Sends a CAN FD frame (bit rate switch) with the 11-bit canId.
  // length is rounded up to the next valid CAN FD length, the added bytes are
  // 0 (e.g. 10 -> 12). At most 64 bytes.
  bool Send(uint16_t canId, const uint8_t *data, size_t length);

  // Waits up to timeoutMs for the next data frame. Error frames received in
  // the meantime update BusState and the wait goes on.
  // Returns false on timeout or on a socket error.
  bool Receive(CanFrame &frame, unsigned timeoutMs);

  // Drops every frame already received and not read yet
  void Flush();

  static const char *BusStateToString(BusState state);

private:
  // FRAME: a data frame for the caller. SKIPPED: something was read but it is
  // not returned (error frame, extended id...): read again. EMPTY: nothing to
  // read. ERROR: socket error.
  enum class ReadResult { FRAME, SKIPPED, EMPTY, ERROR };
  // Reads one frame without waiting
  ReadResult readOne(CanFrame &frame);
  void handleErrorFrame(uint32_t canId, const uint8_t *data);
  void setBusState(BusState state);
  // Interface down or removed: the socket is unusable
  static bool isFatalErrno(int err);
  // Next valid CAN FD length (0..8, 12, 16, 20, 24, 32, 48, 64)
  static size_t fdLength(size_t length);

  int socket_fd{-1};
  std::string interfaceName;
  bool failed{false};
  BusState busState{BusState::ACTIVE};
  LogThrottle txErrorLog{5000};
  LogThrottle rxErrorLog{5000};
};

#endif // CAN_BUS_H
