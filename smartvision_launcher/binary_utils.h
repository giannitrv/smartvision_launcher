#ifndef BINARY_UTILS_H
#define BINARY_UTILS_H

#include <cstddef>
#include <cstdint>

// Helpers shared by the boot loader protocol and the firmware files
namespace binary {

// Standard CRC-32 (IEEE 802.3, the same as zlib), as the boot loader
inline uint32_t Crc32(const uint8_t *data, size_t length) {
  uint32_t crc = 0xFFFFFFFFu;
  for (size_t i = 0; i < length; i++) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; bit++) {
      crc = (crc & 1u) ? (crc >> 1) ^ 0xEDB88320u : crc >> 1;
    }
  }
  return ~crc;
}

// Multi-byte fields of the protocol and of the header are little-endian
inline uint16_t GetU16(const uint8_t *src) {
  return static_cast<uint16_t>(src[0] | (src[1] << 8));
}

inline uint32_t GetU32(const uint8_t *src) {
  return static_cast<uint32_t>(src[0]) | (static_cast<uint32_t>(src[1]) << 8) |
         (static_cast<uint32_t>(src[2]) << 16) | (static_cast<uint32_t>(src[3]) << 24);
}

inline void PutU32(uint8_t *dst, uint32_t value) {
  dst[0] = static_cast<uint8_t>(value);
  dst[1] = static_cast<uint8_t>(value >> 8);
  dst[2] = static_cast<uint8_t>(value >> 16);
  dst[3] = static_cast<uint8_t>(value >> 24);
}

} // namespace binary

#endif // BINARY_UTILS_H
