#ifndef FIRMWARE_IMAGE_H
#define FIRMWARE_IMAGE_H

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// Application firmware read from a .bin file: the image from APP_START_ADDR,
// header included, as the post-build tool leaves it.
//
// Load() accepts only a file the boot loader would accept, so that a bad file
// is found before any node is erased: magic, header version and size, header
// CRC, node id, vector table address, image size, stack pointer, reset
// handler, image CRC (the same checks of Bootloader_AppCheck()).
class FirmwareImage {
public:
  // std::nullopt if the file cannot be read or is not valid (reason logged)
  static std::optional<FirmwareImage> Load(const std::string &path);

  const std::string &Path() const { return path; }
  // The whole file, to pass to BootloaderNode::Program()
  const std::vector<uint8_t> &Bytes() const { return bytes; }

  uint8_t NodeId() const { return nodeId; }
  uint8_t FwMain() const { return fwMain; }
  uint8_t FwMinor() const { return fwMinor; }
  uint8_t FwPatch() const { return fwPatch; }
  // "1.2.3"
  std::string VersionString() const;
  // Identifies the exact build: compared with the one of the node
  uint32_t ImageCrc32() const { return imageCrc32; }

private:
  FirmwareImage() = default;
  // Empty string if valid, otherwise the reason of the rejection
  std::string validate();

  std::string path;
  std::vector<uint8_t> bytes;
  uint8_t nodeId{0};
  uint8_t fwMain{0};
  uint8_t fwMinor{0};
  uint8_t fwPatch{0};
  uint32_t imageCrc32{0};
};

#endif // FIRMWARE_IMAGE_H
