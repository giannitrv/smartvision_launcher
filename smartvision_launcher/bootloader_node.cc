#include "bootloader_node.h"
#include "binary_utils.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <iostream>

using can_protocol::AppStatus;
using can_protocol::BootloaderMsgId;
namespace bl = can_protocol::bootloader;
using binary::GetU16;
using binary::GetU32;
using binary::PutU32;

namespace {

uint8_t msgId(BootloaderMsgId id) { return static_cast<uint8_t>(id); }

} // namespace

BootloaderNode::BootloaderNode(CanBus &bus, uint8_t id) : canBus(bus), nodeId(id) {}

// ============================================================================
// Exchange with the node
// ============================================================================

std::optional<CanFrame> BootloaderNode::transact(BootloaderMsgId cmd, const uint8_t *data,
                                                 size_t length, unsigned timeoutMs) {
  using Clock = std::chrono::steady_clock;
  const auto device = static_cast<can_protocol::DeviceId>(nodeId);
  const uint8_t expectedAck = static_cast<uint8_t>(msgId(cmd) + 1);

  // Late answers to an earlier command must not be taken for this ACK
  canBus.Flush();
  if (!canBus.Send(can_protocol::MakeCanId(device, msgId(cmd)), data, length)) {
    return std::nullopt;
  }

  // One deadline for the whole wait: other frames on the bus do not extend it
  const Clock::time_point deadline = Clock::now() + std::chrono::milliseconds(timeoutMs);
  while (true) {
    const auto remaining =
        std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now());
    if (remaining.count() <= 0) {
      return std::nullopt;
    }
    CanFrame frame;
    if (!canBus.Receive(frame, static_cast<unsigned>(remaining.count()))) {
      return std::nullopt;
    }
    if (can_protocol::GetDeviceId(frame.canId) == device &&
        can_protocol::GetMessageId(frame.canId) == expectedAck) {
      return frame;
    }
    // Another node, or another message: keep waiting
  }
}

std::optional<bool> BootloaderNode::transactResult(BootloaderMsgId cmd, const uint8_t *data,
                                                   size_t length, unsigned timeoutMs) {
  std::optional<CanFrame> ack = transact(cmd, data, length, timeoutMs);
  if (!ack || ack->length < 1) {
    return std::nullopt;
  }
  return ack->data[0] == 1;
}

// ============================================================================
// Information and start
// ============================================================================

std::optional<BootloaderNode::BootloaderInfo> BootloaderNode::GetBootloaderInfo() {
  std::optional<CanFrame> ack =
      transact(BootloaderMsgId::GET_BL_INFO_CMD, nullptr, 0, bl::COMMAND_TIMEOUT_MS);
  if (!ack || ack->length < 3) {
    return std::nullopt;
  }
  BootloaderInfo info{};
  info.major = ack->data[0];
  info.minor = ack->data[1];
  info.nodeId = ack->data[2];
  return info;
}

std::optional<BootloaderNode::HardwareInfo> BootloaderNode::GetHardwareInfo() {
  std::optional<CanFrame> ack =
      transact(BootloaderMsgId::GET_HW_INFO_CMD, nullptr, 0, bl::COMMAND_TIMEOUT_MS);
  if (!ack || ack->length < 8) {
    return std::nullopt;
  }
  HardwareInfo info{};
  info.deviceId = GetU32(&ack->data[0]);
  info.flashSizeKb = GetU32(&ack->data[4]);
  return info;
}

std::optional<BootloaderNode::AppInfo> BootloaderNode::GetAppInfo() {
  std::optional<CanFrame> ack =
      transact(BootloaderMsgId::GET_APP_INFO_CMD, nullptr, 0, bl::APP_CHECK_TIMEOUT_MS);
  if (!ack || ack->length < 16) {
    return std::nullopt;
  }
  const uint8_t *d = ack->data.data();
  AppInfo info{};
  info.status = static_cast<AppStatus>(d[0]);
  info.fwMain = d[1];
  info.fwMinor = d[2];
  info.fwPatch = d[3];
  info.imageSize = GetU32(&d[4]);
  info.imageCrc32 = GetU32(&d[8]);
  info.headerVersion = GetU16(&d[12]);
  info.nodeId = d[14];
  return info;
}

std::optional<BootloaderNode::RunResult> BootloaderNode::RunApp() {
  std::optional<CanFrame> ack =
      transact(BootloaderMsgId::RUN_APP_CMD, nullptr, 0, bl::APP_CHECK_TIMEOUT_MS);
  if (!ack || ack->length < 2) {
    return std::nullopt;
  }
  RunResult result{};
  result.started = ack->data[0] == 1;
  result.status = static_cast<AppStatus>(ack->data[1]);
  return result;
}

// ============================================================================
// Programming
// ============================================================================

bool BootloaderNode::EraseFlash() {
  // Paragraph 8: on a refusal or a timeout the erase is tried again
  for (int attempt = 1; attempt <= 2; attempt++) {
    std::cout << "[Node " << int(nodeId) << "] Erasing the application area...\n";
    std::optional<bool> erased =
        transactResult(BootloaderMsgId::ERASE_FLASH_CMD, nullptr, 0, bl::ERASE_TIMEOUT_MS);
    if (erased && *erased) {
      return true;
    }
    std::cerr << "[Node " << int(nodeId) << "] Erase "
              << (erased ? "refused" : "timed out") << '\n';
  }
  return false;
}

bool BootloaderNode::Program(const std::vector<uint8_t> &image) {
  if (image.size() <= bl::HEADER_SIZE || image.size() > bl::APP_MAX_SIZE) {
    std::cerr << "[Node " << int(nodeId) << "] Invalid image size: " << image.size()
              << " bytes\n";
    return false;
  }

  for (int attempt = 1; attempt <= MAX_PROGRAM_ATTEMPTS; attempt++) {
    std::cout << "[Node " << int(nodeId) << "] Update, attempt " << attempt << " of "
              << MAX_PROGRAM_ATTEMPTS << '\n';
    const WriteResult result = programOnce(image);
    if (result == WriteResult::OK) {
      std::cout << "[Node " << int(nodeId) << "] Update completed\n";
      return true;
    }
    if (result == WriteResult::FAILED) {
      break;
    }
    // NEEDS_ERASE: the next attempt starts again from the erase
  }
  std::cerr << "[Node " << int(nodeId) << "] Update failed\n";
  return false;
}

BootloaderNode::WriteResult BootloaderNode::programOnce(const std::vector<uint8_t> &image) {
  if (!EraseFlash()) {
    return WriteResult::FAILED;
  }

  // Row order: 1, 2, ..., last, then 0. Row 0 holds the header magic: until it
  // is written the boot loader sees no application (paragraph 6)
  const size_t rowCount = (image.size() + bl::ROW_SIZE - 1) / bl::ROW_SIZE;
  std::vector<size_t> order;
  for (size_t row = 1; row < rowCount; row++) {
    order.push_back(row);
  }
  order.push_back(0);

  size_t sent = 0;
  // Progress logged every 10 %
  int lastDecade = 0;
  for (size_t row : order) {
    // Last row: completed with 0xFF, the value of the erased flash
    std::array<uint8_t, bl::ROW_SIZE> data;
    data.fill(0xFF);
    const size_t offset = row * bl::ROW_SIZE;
    const size_t length = std::min<size_t>(bl::ROW_SIZE, image.size() - offset);
    std::copy(image.begin() + offset, image.begin() + offset + length, data.begin());

    // Rows of 0xFF only are already as the erase left them
    const bool erasedRow =
        std::all_of(data.begin(), data.end(), [](uint8_t b) { return b == 0xFF; });
    if (!erasedRow) {
      const WriteResult result =
          writeRow(bl::APP_START_ADDR + static_cast<uint32_t>(offset), data.data());
      if (result != WriteResult::OK) {
        return result;
      }
    }

    sent++;
    const int percent = static_cast<int>(sent * 100 / order.size());
    if (percent / 10 > lastDecade) {
      std::cout << "[Node " << int(nodeId) << "] Written " << percent << "%\n";
      lastDecade = percent / 10;
    }
  }

  // The boot loader must see the application valid, with the CRC of the file
  std::optional<AppInfo> info = GetAppInfo();
  if (!info) {
    // A half programmed double word stops the boot loader at every check
    // (paragraph 8): erase and start over
    std::cerr << "[Node " << int(nodeId) << "] No answer to the final check\n";
    return WriteResult::NEEDS_ERASE;
  }
  const uint32_t expectedCrc = GetU32(&image[bl::HEADER_IMAGE_CRC_OFFSET]);
  if (info->status != AppStatus::OK || info->imageCrc32 != expectedCrc) {
    std::cerr << "[Node " << int(nodeId) << "] Final check failed: "
              << can_protocol::AppStatusToString(info->status) << ", CRC 0x" << std::hex
              << info->imageCrc32 << " expected 0x" << expectedCrc << std::dec << '\n';
    return WriteResult::NEEDS_ERASE;
  }
  return WriteResult::OK;
}

BootloaderNode::WriteResult BootloaderNode::writeRow(uint32_t address, const uint8_t *row) {
  int deliveryAttempts = 0;
  bool rejectedOnce = false;

  while (true) {
    const WriteResult result = sendRow(address, row);
    switch (result) {
    case WriteResult::OK:
    case WriteResult::NEEDS_ERASE:
    case WriteResult::FAILED:
      return result;
    case WriteResult::RETRY:
      // Nothing programmed: the row is sent again, a few times
      deliveryAttempts++;
      if (deliveryAttempts >= MAX_ROW_ATTEMPTS) {
        std::cerr << "[Node " << int(nodeId) << "] No answer at 0x" << std::hex << address
                  << std::dec << '\n';
        return WriteResult::FAILED;
      }
      break;
    case WriteResult::REJECTED:
      // CRC error (row untouched) or programming error (row partially
      // written): the ACK does not tell which. One more try, then erase.
      if (rejectedOnce) {
        std::cerr << "[Node " << int(nodeId) << "] Row 0x" << std::hex << address << std::dec
                  << " refused twice: erase and start over\n";
        return WriteResult::NEEDS_ERASE;
      }
      rejectedOnce = true;
      break;
    }
    std::cerr << "[Node " << int(nodeId) << "] Row 0x" << std::hex << address << std::dec
              << " sent again\n";
  }
}

BootloaderNode::WriteResult BootloaderNode::sendRow(uint32_t address, const uint8_t *row) {
  // START_FLASH_WRITE: [addr:4][crc32:4]
  uint8_t start[8];
  PutU32(&start[0], address);
  PutU32(&start[4], binary::Crc32(row, bl::ROW_SIZE));
  std::optional<bool> opened = transactResult(BootloaderMsgId::START_FLASH_WRITE_CMD, start,
                                              sizeof(start), bl::COMMAND_TIMEOUT_MS);
  if (!opened) {
    return WriteResult::RETRY;
  }
  if (!*opened) {
    std::cerr << "[Node " << int(nodeId) << "] Address 0x" << std::hex << address << std::dec
              << " refused\n";
    return WriteResult::FAILED;
  }

  const uint32_t chunkCount = bl::ROW_SIZE / bl::CHUNK_SIZE;
  for (uint32_t chunk = 0; chunk < chunkCount; chunk++) {
    std::optional<bool> stored =
        transactResult(BootloaderMsgId::FLASH_CHUNK_CMD, row + chunk * bl::CHUNK_SIZE,
                       bl::CHUNK_SIZE, bl::COMMAND_TIMEOUT_MS);
    const bool lastChunk = chunk == chunkCount - 1;
    if (!lastChunk) {
      // Chunks 0-2 are only stored in RAM: the row restarts from START
      if (!stored || !*stored) {
        return WriteResult::RETRY;
      }
      continue;
    }
    // Last chunk: the boot loader checks the CRC, programs and reads back
    if (!stored) {
      // Unknown whether the row has been programmed
      std::cerr << "[Node " << int(nodeId) << "] No ACK for the last chunk at 0x" << std::hex
                << address << std::dec << ": erase and start over\n";
      return WriteResult::NEEDS_ERASE;
    }
    if (!*stored) {
      return WriteResult::REJECTED;
    }
  }
  return WriteResult::OK;
}
