# Hardware support

Board definitions for PlatformIO. Each `*.json` file pairs with a variant
directory under [`../variants/<arch>/<name>/`](../variants/) and a
PlatformIO env in the variant's `platformio.ini`.

The fork inherits all upstream Meshtastic board support; the matrix below
focuses on which **official-mesh privacy features** are available on each
board, since that's where the variants diverge from stock.

## Privacy feature flags

| Flag | Default | What it gates | Source |
|---|---|---|---|
| `HAS_RAW_RECV_SCAN` | `1` | Multi-SF / multi-channel passive sweep on port 358 (`/scan` in meshbot). | [`src/configuration.h`](../src/configuration.h) |
| `HAS_RADIO_DIAG_WINDOWED` | `1` | Windowed RF diagnostics on port 363 (jamming detector, channel utilization). | [`src/configuration.h`](../src/configuration.h) |
| `HAS_REPLAY_COUNTER` | `0` | Reserved for a future firmware-side XEdDSA-aware replay counter. Today the counter lives in meshbot (`pure/replay_counter.py`). | [`src/configuration.h`](../src/configuration.h) |
| `HAS_RFFI_COUNTERMEASURES` | `1` | RF-fingerprinting countermeasures on port 365 (TX-power dither). Three runtime gates still guard actual application: regulatory ACK, ENABLE opcode, dither_mask. | [`src/configuration.h`](../src/configuration.h) |
| `HAS_WIREGUARD` | unset → off | On-device WireGuard client on port 359. Currently only opted-in from `heltec_v4` and `tbeam-s3-core` variant `platformio.ini`. | variant `platformio.ini` |
| `ARCH_ESP32` | implied | WiFi-dependent modules (port 356 multi-WiFi, port 359 WireGuard) require an ESP32-family chip. nRF52 variants do not get these ports. | `pio` arch detection |

## Hardware support matrix (well-known boards)

| Variant | Arch | Multi-WiFi (356) | WireGuard (359) | RFFI (365) | Raw Recv Scan (358) | Radio Diag (363) |
|---|---|---|---|---|---|---|
| `heltec-v4` | ESP32-S3 | yes | **yes** | yes | yes | yes |
| `tbeam-s3-core` | ESP32-S3 | yes | **yes** | yes | yes | yes |
| `heltec-v3` | ESP32-S3 | yes | no | yes | yes | yes |
| `heltec_wireless_tracker` | ESP32-S3 | yes | no | yes | yes | yes |
| `tbeam` | ESP32 | yes | no | yes | yes | yes |
| `rak4631` | nRF52840 | no | no | yes | yes | yes |
| `heltec_mesh_node_t114` | nRF52840 | no | no | yes | yes | yes |

A "yes" in the WiFi columns just means the chip supports it — actual usage
still requires the operator-side capability ACK (port 350) and the per-feature
enable opcodes documented in [`../PRIVATE_PORTS.md`](../PRIVATE_PORTS.md).

To check what your board supports, build it and `/help` from a meshbot or
firmware-cli session against it — the capability bitmap on port 350 advertises
exactly which ports the device is willing to handle.

## Adding a new board

1. Copy a similar `<arch>/<name>.json` from this directory; edit the chip,
   flash, and pin map.
2. Add a variant directory under `../variants/<arch>/<name>/` with a
   `variant.h` and a `platformio.ini` env.
3. If your board is the first of its kind to opt into WireGuard or another
   non-default flag, add the `-D HAS_<FLAG>=1` build flag to the variant's
   `platformio.ini`.
4. Regenerate the CI matrix: `./bin/generate_ci_matrix.py`.
5. Build: `pio run -e <your-env>`.
6. See [`../BUILD.md`](../BUILD.md) for the full build walkthrough and flag
   semantics.

## Where the modules live

- Privacy modules: [`../src/modules/`](../src/modules/) (one `.cpp` per port; gating
  in [`../src/modules/Modules.cpp`](../src/modules/Modules.cpp))
- WiFi & WireGuard: [`../src/mesh/wifi/`](../src/mesh/wifi/)
- Capability bitmap: [`../src/mesh/PrivatePortnums.h`](../src/mesh/PrivatePortnums.h)
- Threat model and per-port specs: [`../PRIVATE_PORTS.md`](../PRIVATE_PORTS.md)
