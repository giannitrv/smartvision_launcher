#ifndef LAUNCHER_H
#define LAUNCHER_H

#include "bootloader_node.h"
#include "can_bus.h"
#include "firmware_image.h"
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>

// Brings every CAN node to the firmware of the firmware folder, then starts
// the applications.
//
// Sequence (Run()):
//   1. load and validate the .bin files of the folder (one per node id)
//   2. reset the nodes (APP_RESET in broadcast): all of them are now in the
//      boot loader, also when only the SBC has been restarted
//   3. discovery: GET_BL_INFO in broadcast, repeated until every node with a
//      firmware file answers (or the discovery timeout)
//   4. GET_APP_INFO from every node found
//   5. update, one node at a time, the nodes whose application differs from
//      the file (image CRC) or is not valid
//   6. RUN_APP to every node found, updated or not: with the boot loader
//      waiting for RUN_APP, a node not started stays in the boot loader
//   7. summary
//
// A node that is missing or fails does not stop the others: it is reported
// in the summary and the exit code is 1.
class Launcher {
public:
  struct Options {
    std::string interfaceName{"can0"};
    std::string firmwareDir{"/opt/smartvision/firmware"};
    // Everything but the programming: the nodes are still reset and started
    bool dryRun{false};
    // Update also the nodes that already have the firmware of the file
    bool force{false};
    // Reset and update only this node (the others are left running)
    std::optional<uint8_t> onlyNode;
    // How long the discovery waits for the nodes with a firmware file
    unsigned discoveryTimeoutMs{3000};
  };

  // Time for the nodes to restart in the boot loader after APP_RESET
  static constexpr unsigned RESET_WAIT_MS = 200;
  // Collection window of the answers to one broadcast GET_BL_INFO
  static constexpr unsigned DISCOVERY_WINDOW_MS = 200;

  explicit Launcher(const Options &options);

  // Exit code: 0 if every node is up to date and started, 1 otherwise
  int Run();

private:
  struct NodeInfo {
    BootloaderNode::BootloaderInfo bootloader;
    // std::nullopt: no answer to GET_APP_INFO (application corrupted, see
    // paragraph 8 of the protocol)
    std::optional<BootloaderNode::AppInfo> app;
  };

  // What happened to a node, for the summary
  struct Outcome {
    std::string update;
    std::string start;
    bool error{false};
  };

  void loadImages();
  void resetNodes();
  void discoverNodes();
  // One broadcast GET_BL_INFO, answers collected for DISCOVERY_WINDOW_MS
  void collectBootloaderInfo();
  bool allExpectedFound() const;
  void readAppInfo();
  void updateNodes();
  void startNodes();
  void printSummary() const;

  bool needsUpdate(const NodeInfo &node, const FirmwareImage &image) const;
  bool selected(uint8_t nodeId) const;
  void setUpdate(uint8_t nodeId, const std::string &text, bool error);
  void setStart(uint8_t nodeId, const std::string &text, bool error);

  Options options;
  CanBus canBus;
  // nodeId -> valid firmware file of the folder
  std::map<uint8_t, FirmwareImage> images;
  // nodeId -> node found on the bus
  std::map<uint8_t, NodeInfo> nodes;
  std::map<uint8_t, Outcome> outcomes;
  // Errors not tied to a node (unreadable files, CAN interface)
  int generalErrors{0};
};

#endif // LAUNCHER_H
