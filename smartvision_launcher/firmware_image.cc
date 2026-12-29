#include "firmware_image.h"
#include "binary_utils.h"
#include "can_protocol.h"
#include <fstream>
#include <iostream>
#include <iterator>

namespace bl = can_protocol::bootloader;
using binary::GetU16;
using binary::GetU32;

std::optional<FirmwareImage> FirmwareImage::Load(const std::string &path) {
  std::ifstream file(path, std::ios::binary);
  if (!file) {
    std::cerr << "[Firmware] Cannot open " << path << '\n';
    return std::nullopt;
  }

  FirmwareImage image;
  image.path = path;
  // C++: istreambuf_iterator reads the whole file, byte by byte
  image.bytes.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());

  const std::string error = image.validate();
  if (!error.empty()) {
    std::cerr << "[Firmware] " << path << " rejected: " << error << '\n';
    return std::nullopt;
  }
  return image;
}

std::string FirmwareImage::validate() {
  const size_t size = bytes.size();
  if (size <= bl::HEADER_SIZE) {
    return "file too short (" + std::to_string(size) + " bytes)";
  }
  if (size > bl::APP_MAX_SIZE) {
    return "file larger than the application area (" + std::to_string(size) + " bytes)";
  }
  const uint8_t *header = bytes.data();

  // Header format
  if (GetU32(header + bl::HEADER_MAGIC_OFFSET) != bl::HEADER_MAGIC) {
    return "header magic missing (not an application image?)";
  }
  if (GetU16(header + bl::HEADER_VERSION_OFFSET) != bl::HEADER_VERSION ||
      GetU16(header + bl::HEADER_SIZE_OFFSET) != bl::HEADER_SIZE) {
    return "header version or size not supported";
  }
  // Header integrity: CRC32 of every byte before headerCrc32. A file not
  // processed by the post-build tool has 0 here
  if (binary::Crc32(header, bl::HEADER_CRC_OFFSET) != GetU32(header + bl::HEADER_CRC_OFFSET)) {
    return "header CRC wrong (file not processed by the post-build tool?)";
  }

  nodeId = header[bl::HEADER_NODE_ID_OFFSET];
  fwMain = header[bl::HEADER_FW_MAIN_OFFSET];
  fwMinor = header[bl::HEADER_FW_MINOR_OFFSET];
  fwPatch = header[bl::HEADER_FW_PATCH_OFFSET];
  imageCrc32 = GetU32(header + bl::HEADER_IMAGE_CRC_OFFSET);
  const uint32_t imageSize = GetU32(header + bl::HEADER_IMAGE_SIZE_OFFSET);

  // 0 is the broadcast id, it cannot be the id of a node
  if (nodeId == 0 || nodeId > can_protocol::MAX_NODE_ID) {
    return "node id " + std::to_string(nodeId) + " out of range 1.." +
           std::to_string(can_protocol::MAX_NODE_ID);
  }
  // Layout: vector table right after the header, the image is the rest of
  // the file (every byte written is covered by the image CRC)
  if (GetU32(header + bl::HEADER_IVT_ADDRESS_OFFSET) != bl::VECTOR_ADDR) {
    return "vector table address is not 0x08008200";
  }
  if (imageSize < 8 || bl::HEADER_SIZE + imageSize != size) {
    return "image size in the header (" + std::to_string(imageSize) +
           ") does not match the file (" + std::to_string(size - bl::HEADER_SIZE) + ")";
  }

  // Vector table: initial stack pointer in SRAM, reset handler in the image
  const uint8_t *vectors = header + bl::HEADER_SIZE;
  const uint32_t stackPointer = GetU32(vectors);
  const uint32_t resetHandler = GetU32(vectors + 4);
  if (stackPointer <= bl::SRAM_START || stackPointer > bl::SRAM_END ||
      (stackPointer & 0x3u) != 0) {
    return "initial stack pointer not valid";
  }
  const uint32_t handlerAddress = resetHandler & ~0x1u;
  if ((resetHandler & 0x1u) == 0 || handlerAddress < bl::VECTOR_ADDR ||
      handlerAddress >= bl::VECTOR_ADDR + imageSize) {
    return "reset handler not valid";
  }

  // Image integrity
  if (binary::Crc32(vectors, imageSize) != imageCrc32) {
    return "image CRC wrong";
  }
  return "";
}

std::string FirmwareImage::VersionString() const {
  return std::to_string(fwMain) + "." + std::to_string(fwMinor) + "." + std::to_string(fwPatch);
}
