#ifndef BOOTLOADER_NODE_H
#define BOOTLOADER_NODE_H

#include "can_bus.h"
#include "can_protocol.h"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

// Client of the boot loader of one node (protocol: PROTOCOLLO_CAN.md of the
// bootloader_g0 project).
//
// Blocking: every command is sent and its ACK awaited before returning
// (stop-and-wait). The methods returning std::optional give std::nullopt when
// the ACK does not arrive in time.
//
// One object for each node to update: it keeps no state between the
// commands, a new object starts clean.
class BootloaderNode {
public:
  struct BootloaderInfo {
    uint8_t major;
    uint8_t minor;
    uint8_t nodeId;
  };

  struct HardwareInfo {
    uint32_t deviceId;    // DBG_IDCODE, 0x467 for STM32G0B1
    uint32_t flashSizeKb;
  };

  // Application in flash. The fields after status are valid only if the
  // header is intact (HeaderValid()), otherwise they are 0.
  struct AppInfo {
    can_protocol::AppStatus status;
    uint8_t fwMain;
    uint8_t fwMinor;
    uint8_t fwPatch;
    uint32_t imageSize;
    uint32_t imageCrc32;
    uint16_t headerVersion;
    uint8_t nodeId;

    bool HeaderValid() const {
      return status != can_protocol::AppStatus::NO_APP &&
             status != can_protocol::AppStatus::HEADER_FORMAT &&
             status != can_protocol::AppStatus::HEADER_CRC;
    }
  };

  struct RunResult {
    bool started;                   // false: start refused, see status
    can_protocol::AppStatus status;
  };

  BootloaderNode(CanBus &bus, uint8_t nodeId);

  BootloaderNode(const BootloaderNode &) = delete;
  BootloaderNode &operator=(const BootloaderNode &) = delete;

  uint8_t NodeId() const { return nodeId; }

  // Information commands
  std::optional<BootloaderInfo> GetBootloaderInfo();
  std::optional<HardwareInfo> GetHardwareInfo();
  std::optional<AppInfo> GetAppInfo();

  // Checks the application and starts it. Once started the boot loader no
  // longer answers: the application does.
  std::optional<RunResult> RunApp();

  // Erases the whole application area (some seconds). Retried once.
  bool EraseFlash();

  // Whole update: erase, every row of the image (header row last), then
  // check that the boot loader reports the application valid, with the image
  // CRC of the file. On an error that needs a new erase the update starts
  // over, at most MAX_PROGRAM_ATTEMPTS times.
  //
  // image: the .bin of the application, from APP_START_ADDR (header
  // included), already filled by the post-build tool.
  bool Program(const std::vector<uint8_t> &image);

  static constexpr int MAX_PROGRAM_ATTEMPTS = 2;
  // A row whose data did not reach the node is sent again up to this many times
  static constexpr int MAX_ROW_ATTEMPTS = 3;

private:
  // Result of a row, and of one attempt of Program()
  enum class WriteResult {
    OK,
    RETRY,        // data not delivered, nothing programmed: send the row again
    REJECTED,     // last chunk refused: row CRC error (nothing programmed) or
                  // programming error (row partially programmed)
    NEEDS_ERASE,  // the row may be partially programmed: erase and start over
    FAILED        // stop: address refused, link lost or erase failed
  };

  // Sends cmd to this node and waits for its ACK (cmd + 1) from this node,
  // at most timeoutMs in total. Frames received from the earlier exchanges
  // are dropped before sending.
  std::optional<CanFrame> transact(can_protocol::BootloaderMsgId cmd, const uint8_t *data,
                                   size_t length, unsigned timeoutMs);
  // ACK with a single result byte: true if it arrived and is 1
  std::optional<bool> transactResult(can_protocol::BootloaderMsgId cmd, const uint8_t *data,
                                     size_t length, unsigned timeoutMs);

  // Erase, rows, check: one attempt of Program(). OK, NEEDS_ERASE or FAILED
  WriteResult programOnce(const std::vector<uint8_t> &image);
  // One row with its retries (paragraph 8 of the protocol). OK, NEEDS_ERASE
  // or FAILED
  WriteResult writeRow(uint32_t address, const uint8_t *row);
  // START_FLASH_WRITE + 4 FLASH_CHUNK, a single time
  WriteResult sendRow(uint32_t address, const uint8_t *row);

  CanBus &canBus;
  uint8_t nodeId;
};

#endif // BOOTLOADER_NODE_H
