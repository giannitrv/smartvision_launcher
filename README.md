# SmartVision Launcher

Firmware updater for the SmartVision CAN nodes. It runs on the SBC at every
boot, before SmartVision: it brings every node to the firmware stored in a
folder on the SBC, over the CAN FD bus, then starts the node applications. No
programmer has to be connected to the microcontrollers.

The nodes run the `bootloader_g0` boot loader (STM32G0B1). Its CAN protocol is
described in `docs/PROTOCOLLO_CAN.md` of that project.

---

## How it works

Every run follows the same sequence, whatever the state the nodes are in:

1. **Firmware folder.** Every `.bin` file is loaded and validated with the same
   checks the boot loader does (header, CRCs, vector table). A bad file is
   rejected before any node is touched. The node a file is meant for comes
   from its header, not from the file name.
2. **Reset.** `APP_RESET` in broadcast: every node restarts in the boot loader,
   also when only the SBC has been restarted and the nodes were running.
3. **Discovery.** `GET_BL_INFO` in broadcast, repeated until every node with a
   firmware file has answered, or until the discovery timeout (3 s by default).
4. **Application information.** `GET_APP_INFO` from every node found: status,
   version and CRC of the application in flash.
5. **Update.** One node at a time, only the nodes that need it (table below).
6. **Start.** `RUN_APP` to every node found, updated or not. The boot loader
   waits for this command, so a node that is not started stays in the boot
   loader.
7. **Summary.** One line per node; exit code 0 or 1.

A node that is missing or fails does not stop the others: it is reported in
the summary.

### When a node is updated

| Firmware file | Node on the bus | Action |
|---|---|---|
| Yes | Valid application, same image CRC | Started, not updated |
| Yes | Different CRC, or application not valid | Updated, then started |
| Yes | No answer to `GET_APP_INFO` | Updated (application corrupted) |
| Yes | Not found | Error: node missing |
| No | Valid application | Started, not updated (not an error) |
| No | No valid application | Error: start refused |
| Two files for the same node | – | Error: node not updated, only started |

The comparison uses the **image CRC**, not the version number: the folder is
the reference, so an older file (downgrade) updates the node as well, and two
builds with the same version are still told apart. `--force` updates the nodes
even when the CRC matches.

### Update of a node

Erase of the application area, then the image one 256 bytes row at a time
(stop-and-wait, every row checked with its CRC by the boot loader). The header
row goes last: until it is written the boot loader sees no application, so an
interrupted update never leaves a half application that could be started.
At the end the boot loader must report the application valid with the CRC of
the file.

Errors are handled as in paragraph 8 of the protocol: a row that did not reach
the node is sent again (up to 3 times), a row that may be partially programmed
restarts the whole update from the erase (at most 2 attempts).

---

## Requirements

* **CAN FD interface** `can0` (1 Mbit/s nominal, 2 Mbit/s data). The launcher
  refuses a classic CAN interface. `smartvision-can.service` configures it at
  boot (see [systemd](#install-on-the-sbc)).
* **Nodes with the `bootloader_g0` boot loader**, built with
  `BOOTLOADER_WAIT_RUN_CMD` (the node waits for `RUN_APP` at every reset).
* **Node applications** that restart on `APP_RESET`: message id `0x20`,
  standard id `(nodeId << 6) | 0x20` or `0x020` in broadcast, any length; the
  application calls `NVIC_SystemReset()`. The id is reserved, no application
  may use it for anything else. Without it a node that is running when the
  launcher starts is not found, and keeps its firmware.
* No runtime libraries: the executable needs only the C++ standard library.

### Firmware files

One `.bin` per node in the firmware folder (default
`/opt/smartvision/firmware`), as produced by the application build:

* the binary from `0x08008000`, the 512 bytes header included;
* header filled by the post-build tool: `imageSize`, `imageCrc32` and
  `headerCrc32`. A file straight from the compiler has them at 0 and is
  rejected ("header CRC wrong");
* `imageSize` equal to the file size minus 512 bytes: every byte sent to the
  node is covered by the image CRC;
* `nodeId` of the header between 1 and 31: the node the file is for.

Other files in the folder (not `.bin`) are ignored.

---

## Build

Cross-compilation for `aarch64` runs inside a Docker container, as for
SmartVision:

```bash
./build.sh                 # release        -> build_aarch64/smartvision_launcher
./build.sh debug           # debug symbols  -> build_aarch64_debug/smartvision_launcher
./build.sh relwithdebinfo  #                -> build_aarch64_relwithdebinfo/smartvision_launcher
```

---

## Install on the SBC

Copy the executable and the systemd units:

```bash
scp build_aarch64/smartvision_launcher systemd/*.service user@<IP_ADDRESS>:/tmp/
```

On the SBC:

```bash
sudo mkdir -p /opt/smartvision/bin /opt/smartvision/firmware
sudo install -m 755 /tmp/smartvision_launcher /opt/smartvision/bin/
sudo install -m 644 /tmp/smartvision-can.service /tmp/smartvision-launcher.service /etc/systemd/system/
sudo systemctl daemon-reload
sudo systemctl enable --now smartvision-can smartvision-launcher
```

New firmware: copy the `.bin` into `/opt/smartvision/firmware` (replacing the
old file of the same node), then reboot or run
`sudo systemctl start smartvision-launcher`.

| Unit | Purpose |
|---|---|
| `smartvision-can.service` | Brings `can0` up in CAN FD mode with automatic bus-off restart. Separate unit because `ip link` needs root. |
| `smartvision-launcher.service` | Runs the launcher once per boot, after the CAN interface and before `smartvision.service`. Runs without privileges (`DynamicUser`). |

A failed run leaves `smartvision-launcher` in the `failed` state but does not
stop SmartVision: `Before=` only orders the two units, and SmartVision reports
the nodes that do not answer. Restarting SmartVision does not run the launcher
again (no node is reset while the system runs).

Result and log of the last run:

```bash
systemctl status smartvision-launcher
journalctl -u smartvision-launcher -b
```

---

## Usage

The service runs it with the default folder; it can also be started by hand
(stop SmartVision first: both use the bus):

```bash
smartvision_launcher [options]
```

| Option | Meaning |
|---|---|
| `--interface NAME` | CAN FD interface (default `can0`) |
| `--firmware-dir DIR` | Folder of the `.bin` files (default `/opt/smartvision/firmware`) |
| `--node N` | Reset and update only node `N` (1–31); the other nodes keep running |
| `--force` | Update also the nodes that already have the firmware of the file |
| `--dry-run` | Everything but the programming: shows what would be updated. The nodes are still reset and started |
| `--discovery-ms MS` | Discovery timeout (default 3000) |
| `--help` | Usage |

Exit code: `0` every node up to date and started, `1` at least one error (see
the summary), `2` invalid options.

Example summary:

```text
[Launcher] Summary
  ok    node 1: updated to version 1.3.0; started
  ok    node 2: up to date (version 1.1.0); started
  ERROR node 3: not found on the bus
  ok    node 4: no firmware file, not updated; started
  ERROR node 5: no firmware file, not updated; start refused: NO_APP
  ERROR 1 firmware file/folder error(s), see the log
```

### Timing

A run without updates takes about one second. A missing node adds the whole
discovery timeout. An update is dominated by the erase of the application area
(5–10 s per node); the rows themselves take well under a second for a typical
application.

---

## Troubleshooting

| Message | Cause |
|---|---|
| `Interface can0 is not configured for CAN FD` | `can0` is classic CAN: check `smartvision-can.service` (`ip -details link show can0`) |
| `node N: not found on the bus` | Node off, wiring, or its application does not handle `APP_RESET` (it is still running) |
| `rejected: header CRC wrong` | File not processed by the post-build tool |
| `rejected: image size ... does not match the file` | File truncated or padded after the post-build tool |
| `two firmware files` | Two `.bin` with the same `nodeId` in the folder: remove one |
| `start refused: NO_APP` / `IMAGE_CRC` | No valid application on the node and no file to restore it: add its `.bin` |
| `No answer to the final check` | The node did not answer after the programming: the update is retried from the erase |

To watch the traffic: `candump -td can0`.

---

## Project structure

| File | Role |
|---|---|
| `smartvision_launcher/main.cc` | Command line options, exit code |
| `smartvision_launcher/launcher.*` | The sequence above: folder, reset, discovery, plan, updates, start, summary |
| `smartvision_launcher/bootloader_node.*` | Blocking client of the boot loader of one node: commands, `Program()` with the error recovery |
| `smartvision_launcher/firmware_image.*` | Loads and validates a `.bin` |
| `smartvision_launcher/can_bus.*` | SocketCAN CAN FD: `Send()`, `Receive()` with timeout, `Flush()` |
| `smartvision_launcher/can_protocol.h` | CAN ids, boot loader messages, header layout, timeouts |
| `smartvision_launcher/binary_utils.h` | CRC-32 (as zlib) and little-endian fields |
| `systemd/` | `smartvision-can.service`, `smartvision-launcher.service` |

---

## License

This project is licensed under the MIT License. See the [LICENSE](LICENSE) file for the full text.
