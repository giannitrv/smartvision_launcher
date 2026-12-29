#include "launcher.h"
#include "can_protocol.h"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <thread>
#include <vector>

using can_protocol::AppStatus;
using can_protocol::BootloaderMsgId;
using Clock = std::chrono::steady_clock;

namespace {

std::string versionString(const BootloaderNode::AppInfo &app) {
  return std::to_string(app.fwMain) + "." + std::to_string(app.fwMinor) + "." +
         std::to_string(app.fwPatch);
}

// Milliseconds left before deadline, 0 if passed
unsigned remainingMs(Clock::time_point deadline) {
  const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now());
  return left.count() > 0 ? static_cast<unsigned>(left.count()) : 0;
}

} // namespace

Launcher::Launcher(const Options &opts) : options(opts) {}

int Launcher::Run() {
  loadImages();

  if (canBus.Open(options.interfaceName) != 0) {
    std::cerr << "[Launcher] CAN interface " << options.interfaceName
              << " not available: nothing can be done\n";
    return 1;
  }

  resetNodes();
  discoverNodes();
  readAppInfo();
  updateNodes();
  startNodes();
  printSummary();

  bool nodeErrors = std::any_of(outcomes.begin(), outcomes.end(),
                                [](const auto &entry) { return entry.second.error; });
  return (nodeErrors || generalErrors > 0) ? 1 : 0;
}

// ============================================================================
// 1. Firmware folder
// ============================================================================

void Launcher::loadImages() {
  namespace fs = std::filesystem;
  std::error_code ec;
  if (!fs::is_directory(options.firmwareDir, ec)) {
    std::cerr << "[Launcher] Firmware folder " << options.firmwareDir
              << " not found: no node will be updated\n";
    generalErrors++;
    return;
  }

  // Sorted: the same order (and the same log) at every run
  std::vector<fs::path> files;
  for (const fs::directory_entry &entry : fs::directory_iterator(options.firmwareDir, ec)) {
    if (entry.is_regular_file() && entry.path().extension() == ".bin") {
      files.push_back(entry.path());
    }
  }
  std::sort(files.begin(), files.end());

  // Two files for the same node: which one is wanted is unknown, the node is
  // not updated at all
  std::set<uint8_t> duplicated;
  for (const fs::path &file : files) {
    std::optional<FirmwareImage> image = FirmwareImage::Load(file.string());
    if (!image) {
      generalErrors++; // reason already logged
      continue;
    }
    const uint8_t id = image->NodeId();
    auto existing = images.find(id);
    if (existing != images.end()) {
      std::cerr << "[Launcher] Node " << int(id) << ": two firmware files, "
                << existing->second.Path() << " and " << image->Path() << '\n';
      duplicated.insert(id);
      continue;
    }
    std::cout << "[Launcher] Firmware for node " << int(id) << ": " << image->Path()
              << " (version " << image->VersionString() << ", CRC 0x" << std::hex
              << image->ImageCrc32() << std::dec << ")\n";
    // C++: std::move: the image (and its bytes) is moved into the map, not copied
    images.emplace(id, std::move(*image));
  }

  for (uint8_t id : duplicated) {
    images.erase(id);
    setUpdate(id, "not updated: more than one firmware file", true);
  }
}

// ============================================================================
// 2-4. Reset, discovery, application information
// ============================================================================

void Launcher::resetNodes() {
  // Only the selected node, if any: the others keep running
  const uint8_t target = options.onlyNode.value_or(0);
  std::cout << "[Launcher] Reset of "
            << (target == 0 ? std::string("every node") : "node " + std::to_string(target))
            << '\n';
  canBus.Send(can_protocol::MakeCanId(static_cast<can_protocol::DeviceId>(target),
                                      can_protocol::APP_RESET_MSG_ID),
              nullptr, 0);
  std::this_thread::sleep_for(std::chrono::milliseconds(RESET_WAIT_MS));
}

void Launcher::discoverNodes() {
  const Clock::time_point deadline =
      Clock::now() + std::chrono::milliseconds(options.discoveryTimeoutMs);
  // At least one round, then again until every expected node has answered
  do {
    collectBootloaderInfo();
  } while (!allExpectedFound() && remainingMs(deadline) > 0);

  for (const auto &[id, image] : images) {
    if (selected(id) && nodes.count(id) == 0) {
      setUpdate(id, "not found on the bus", true);
    }
  }
}

void Launcher::collectBootloaderInfo() {
  canBus.Flush();
  canBus.Send(can_protocol::MakeCanId(can_protocol::DeviceId::BROADCAST,
                                      static_cast<uint8_t>(BootloaderMsgId::GET_BL_INFO_CMD)),
              nullptr, 0);

  // Every node in the boot loader answers with its own id
  const Clock::time_point windowEnd = Clock::now() + std::chrono::milliseconds(DISCOVERY_WINDOW_MS);
  CanFrame frame;
  while (remainingMs(windowEnd) > 0 && canBus.Receive(frame, remainingMs(windowEnd))) {
    const uint8_t id = static_cast<uint8_t>(can_protocol::GetDeviceId(frame.canId));
    const uint8_t msgId = can_protocol::GetMessageId(frame.canId);
    if (id == 0 || msgId != static_cast<uint8_t>(BootloaderMsgId::GET_BL_INFO_ACK) ||
        frame.length < 3 || nodes.count(id) != 0) {
      continue;
    }
    NodeInfo node{};
    node.bootloader.major = frame.data[0];
    node.bootloader.minor = frame.data[1];
    node.bootloader.nodeId = frame.data[2];
    nodes[id] = node;
    std::cout << "[Launcher] Node " << int(id) << " found, boot loader "
              << int(node.bootloader.major) << "." << int(node.bootloader.minor) << '\n';
  }
}

bool Launcher::allExpectedFound() const {
  for (const auto &[id, image] : images) {
    if (selected(id) && nodes.count(id) == 0) {
      return false;
    }
  }
  return true;
}

void Launcher::readAppInfo() {
  for (auto &[id, node] : nodes) {
    BootloaderNode client(canBus, id);
    // Asked twice: a single lost frame must not look like a corrupted application
    node.app = client.GetAppInfo();
    if (!node.app) {
      node.app = client.GetAppInfo();
    }

    std::cout << "[Launcher] Node " << int(id) << " application: ";
    if (!node.app) {
      std::cout << "no answer (corrupted?)\n";
    } else if (!node.app->HeaderValid()) {
      std::cout << can_protocol::AppStatusToString(node.app->status) << '\n';
    } else {
      std::cout << versionString(*node.app) << ", CRC 0x" << std::hex << node.app->imageCrc32
                << std::dec << ", " << can_protocol::AppStatusToString(node.app->status) << '\n';
    }
  }
}

// ============================================================================
// 5. Update
// ============================================================================

bool Launcher::needsUpdate(const NodeInfo &node, const FirmwareImage &image) const {
  if (options.force || !node.app || node.app->status != AppStatus::OK) {
    return true;
  }
  // The image CRC identifies the build: an older file (downgrade) is a valid
  // reason to update as well
  return node.app->imageCrc32 != image.ImageCrc32();
}

void Launcher::updateNodes() {
  // One node at a time
  for (const auto &[id, image] : images) {
    auto found = nodes.find(id);
    if (found == nodes.end()) {
      continue; // already reported by the discovery, if selected
    }
    if (!selected(id)) {
      setUpdate(id, "not selected (--node), not updated", false);
      continue;
    }
    const NodeInfo &node = found->second;
    const std::string target = "version " + image.VersionString();

    if (!needsUpdate(node, image)) {
      setUpdate(id, "up to date (" + target + ")", false);
      continue;
    }
    if (options.dryRun) {
      setUpdate(id, "would be updated to " + target + " (dry run)", false);
      continue;
    }

    std::cout << "[Launcher] Node " << int(id) << ": update to " << target << '\n';
    BootloaderNode client(canBus, id);
    if (client.Program(image.Bytes())) {
      setUpdate(id, "updated to " + target, false);
    } else {
      setUpdate(id, "update to " + target + " FAILED", true);
    }
  }

  // Nodes without a firmware file are only started
  for (const auto &[id, node] : nodes) {
    if (images.count(id) == 0 && outcomes.count(id) == 0) {
      setUpdate(id, "no firmware file, not updated", false);
    }
  }
}

// ============================================================================
// 6-7. Start and summary
// ============================================================================

void Launcher::startNodes() {
  for (const auto &[id, node] : nodes) {
    BootloaderNode client(canBus, id);
    std::optional<BootloaderNode::RunResult> run = client.RunApp();
    if (!run) {
      setStart(id, "no answer to RUN_APP", true);
    } else if (!run->started) {
      setStart(id, std::string("start refused: ") + can_protocol::AppStatusToString(run->status),
               true);
    } else {
      setStart(id, "started", false);
    }
  }
}

void Launcher::printSummary() const {
  std::cout << "\n[Launcher] Summary\n";
  for (const auto &[id, outcome] : outcomes) {
    std::cout << (outcome.error ? "  ERROR " : "  ok    ") << "node " << int(id) << ": "
              << outcome.update;
    if (!outcome.start.empty()) {
      std::cout << "; " << outcome.start;
    }
    std::cout << '\n';
  }
  if (generalErrors > 0) {
    std::cout << "  ERROR " << generalErrors << " firmware file/folder error(s), see the log\n";
  }
}

bool Launcher::selected(uint8_t nodeId) const {
  return !options.onlyNode || *options.onlyNode == nodeId;
}

void Launcher::setUpdate(uint8_t nodeId, const std::string &text, bool error) {
  Outcome &outcome = outcomes[nodeId];
  outcome.update = text;
  outcome.error = outcome.error || error;
}

void Launcher::setStart(uint8_t nodeId, const std::string &text, bool error) {
  Outcome &outcome = outcomes[nodeId];
  outcome.start = text;
  outcome.error = outcome.error || error;
}
