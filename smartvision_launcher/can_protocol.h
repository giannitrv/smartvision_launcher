#ifndef CAN_PROTOCOL_H
#define CAN_PROTOCOL_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace can_protocol {

// 5 MSB for Device ID (0x00 .. 0x1F)
enum class DeviceId : uint8_t {
  BROADCAST   = 0x00,
  // Expandable up to 31 devices
};

// Highest node id (5 bits)
constexpr uint8_t MAX_NODE_ID = 0x1F;

// 11-bit standard CAN ID encoding:
// Bits [10..6] (5 bits) = Device ID (0..31)
// Bits [5..0]  (6 bits) = Message ID (0..63)
constexpr uint16_t MakeCanId(DeviceId dev, uint8_t msgId) {
  return ((static_cast<uint16_t>(dev) & 0x1F) << 6) | (static_cast<uint16_t>(msgId) & 0x3F);
}

constexpr DeviceId GetDeviceId(uint32_t canId) {
  return static_cast<DeviceId>((canId >> 6) & 0x1F);
}

constexpr uint8_t GetMessageId(uint32_t canId) {
  return static_cast<uint8_t>(canId & 0x3F);
}

// ============================================================================
// BOOT LOADER
// ============================================================================
// Protocol specification: docs/PROTOCOLLO_CAN.md of the bootloader_g0 project

// Restart of the node, sent in broadcast by the launcher before the discovery
// so that every node is in the boot loader, also when the SBC alone has been
// restarted. To be handled by every APPLICATION (NVIC_SystemReset()); the boot
// loader ignores it. Reserved: no application may use this message id.
constexpr uint8_t APP_RESET_MSG_ID = 0x20;

// Every command has an odd message id, its ACK the next one (command + 1)
enum class BootloaderMsgId : uint8_t {
  // Information (read only, also in broadcast)
  GET_BL_INFO_CMD       = 0x21,
  GET_BL_INFO_ACK       = 0x22,
  GET_HW_INFO_CMD       = 0x23,
  GET_HW_INFO_ACK       = 0x24,
  GET_APP_INFO_CMD      = 0x25,
  GET_APP_INFO_ACK      = 0x26,
  // Application start (also in broadcast)
  RUN_APP_CMD           = 0x27,
  RUN_APP_ACK           = 0x28,
  // Flash programming (single node only)
  ERASE_FLASH_CMD       = 0x29,
  ERASE_FLASH_ACK       = 0x2A,
  START_FLASH_WRITE_CMD = 0x2B,
  START_FLASH_WRITE_ACK = 0x2C,
  FLASH_CHUNK_CMD       = 0x2D,
  FLASH_CHUNK_ACK       = 0x2E
};

// Result of the application check in the boot loader (eAppStatus_t): the
// values are the ones sent on the bus
enum class AppStatus : uint8_t {
  OK            = 0,
  NO_APP        = 1, // header magic missing: erased flash or interrupted update
  HEADER_FORMAT = 2, // header version or size not supported
  HEADER_CRC    = 3, // header CRC32
  NODE_ID       = 4, // application built for another node
  LAYOUT        = 5, // vector table address or image size
  VECTOR        = 6, // initial stack pointer or reset handler
  IMAGE_CRC     = 7  // image CRC32
};

inline const char *AppStatusToString(AppStatus status) {
  switch (status) {
    case AppStatus::OK:            return "OK";
    case AppStatus::NO_APP:        return "NO_APP";
    case AppStatus::HEADER_FORMAT: return "HEADER_FORMAT";
    case AppStatus::HEADER_CRC:    return "HEADER_CRC";
    case AppStatus::NODE_ID:       return "NODE_ID";
    case AppStatus::LAYOUT:        return "LAYOUT";
    case AppStatus::VECTOR:        return "VECTOR";
    case AppStatus::IMAGE_CRC:     return "IMAGE_CRC";
    default:                       return "UNKNOWN";
  }
}

namespace bootloader {
// Application area: header, then vector table and code, up to the flash end
constexpr uint32_t APP_START_ADDR = 0x08008000;
constexpr uint32_t APP_END_ADDR   = 0x08080000;
constexpr uint32_t APP_MAX_SIZE   = APP_END_ADDR - APP_START_ADDR;
constexpr uint32_t HEADER_SIZE    = 0x200;
// Vector table of the application, right after the header
constexpr uint32_t VECTOR_ADDR    = APP_START_ADDR + HEADER_SIZE;

// Application header (app_header.h of the boot loader): field offsets
constexpr uint32_t HEADER_MAGIC   = 0x50415653; // "SVAP"
constexpr uint16_t HEADER_VERSION = 0x0001;
constexpr uint32_t HEADER_MAGIC_OFFSET       = 0x000;
constexpr uint32_t HEADER_VERSION_OFFSET     = 0x004;
constexpr uint32_t HEADER_SIZE_OFFSET        = 0x006;
constexpr uint32_t HEADER_NODE_ID_OFFSET     = 0x008;
constexpr uint32_t HEADER_FW_MAIN_OFFSET     = 0x009;
constexpr uint32_t HEADER_FW_MINOR_OFFSET    = 0x00A;
constexpr uint32_t HEADER_FW_PATCH_OFFSET    = 0x00B;
constexpr uint32_t HEADER_IVT_ADDRESS_OFFSET = 0x00C;
constexpr uint32_t HEADER_IMAGE_SIZE_OFFSET  = 0x010;
constexpr uint32_t HEADER_IMAGE_CRC_OFFSET   = 0x014;
// headerCrc32: CRC32 of the header bytes before it
constexpr uint32_t HEADER_CRC_OFFSET         = 0x1FC;

// SRAM of the STM32G0B1 (144 KB): range of the initial stack pointer
constexpr uint32_t SRAM_START = 0x20000000;
constexpr uint32_t SRAM_END   = 0x20024000;

// Flash is written one row at a time, each row sent in 4 chunks
constexpr uint32_t ROW_SIZE   = 256;
constexpr uint32_t CHUNK_SIZE = 64;

// ACK timeouts suggested by the protocol (paragraph 8)
constexpr unsigned ERASE_TIMEOUT_MS = 15000;
// GET_APP_INFO and RUN_APP: the boot loader calculates the image CRC first
constexpr unsigned APP_CHECK_TIMEOUT_MS = 200;
constexpr unsigned COMMAND_TIMEOUT_MS = 50;
} // namespace bootloader

} // namespace can_protocol

#endif // CAN_PROTOCOL_H
