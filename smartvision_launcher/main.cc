#include "can_protocol.h"
#include "launcher.h"
#include <exception>
#include <iostream>
#include <optional>
#include <string>

namespace {

void printUsage(const char *program) {
  std::cout << "Usage: " << program << " [options]\n"
            << "Updates the CAN nodes to the firmware of the folder, then starts them.\n\n"
            << "  --interface NAME     CAN FD interface (default can0)\n"
            << "  --firmware-dir DIR   folder of the .bin files (default "
               "/opt/smartvision/firmware)\n"
            << "  --node N             reset and update only node N (1..31)\n"
            << "  --force              update also the nodes already up to date\n"
            << "  --dry-run            show what would be updated, without programming\n"
            << "  --discovery-ms MS    discovery timeout (default 3000)\n"
            << "  --help               this message\n\n"
            << "Exit code: 0 every node up to date and started, 1 otherwise, 2 bad options.\n";
}

// Number in [min, max], std::nullopt otherwise
std::optional<unsigned long> parseNumber(const std::string &text, unsigned long min,
                                         unsigned long max) {
  try {
    size_t used = 0;
    const unsigned long value = std::stoul(text, &used);
    if (used == text.size() && value >= min && value <= max) {
      return value;
    }
  } catch (const std::exception &) {
    // not a number
  }
  return std::nullopt;
}

} // namespace

int main(int argc, char *argv[]) {
  Launcher::Options options;

  for (int i = 1; i < argc; i++) {
    const std::string arg = argv[i];
    // Options with a value: the value is the next argument
    const bool hasValue = i + 1 < argc;

    if (arg == "--help" || arg == "-h") {
      printUsage(argv[0]);
      return 0;
    } else if (arg == "--force") {
      options.force = true;
    } else if (arg == "--dry-run") {
      options.dryRun = true;
    } else if (arg == "--interface" && hasValue) {
      options.interfaceName = argv[++i];
    } else if (arg == "--firmware-dir" && hasValue) {
      options.firmwareDir = argv[++i];
    } else if (arg == "--node" && hasValue) {
      std::optional<unsigned long> node = parseNumber(argv[++i], 1, can_protocol::MAX_NODE_ID);
      if (!node) {
        std::cerr << "Invalid node id: " << argv[i] << " (1.." << int(can_protocol::MAX_NODE_ID)
                  << ")\n";
        return 2;
      }
      options.onlyNode = static_cast<uint8_t>(*node);
    } else if (arg == "--discovery-ms" && hasValue) {
      std::optional<unsigned long> ms = parseNumber(argv[++i], 0, 60000);
      if (!ms) {
        std::cerr << "Invalid discovery timeout: " << argv[i] << '\n';
        return 2;
      }
      options.discoveryTimeoutMs = static_cast<unsigned>(*ms);
    } else {
      std::cerr << "Unknown option or missing value: " << arg << "\n\n";
      printUsage(argv[0]);
      return 2;
    }
  }

  Launcher launcher(options);
  return launcher.Run();
}
