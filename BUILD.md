# Building official-mesh firmware

## Quick start

```bash
# List available environments
pio run --list-targets

# Build a specific board
pio run -e heltec-v4
pio run -e tbeam-s3-core
pio run -e rak4631

# Upload to the connected device
pio run -e heltec-v4 -t upload

# Monitor serial output
pio device monitor
```

PlatformIO discovers environments from the variant directories under
[`variants/`](variants/). A given `pio run -e <name>` invocation looks up
the matching `[env:<name>]` block in `variants/<arch>/<name>/platformio.ini`,
which inherits common settings from `variants/<arch>/<arch>.ini` and the
top-level [`platformio.ini`](platformio.ini).

## Privacy feature flags

Compile-time defaults live in [`src/configuration.h`](src/configuration.h);
variant `platformio.ini` files override them per board. `0` disables the
feature; `1` enables it (subject to runtime gates documented in
[`PRIVATE_PORTS.md`](PRIVATE_PORTS.md)).

| Flag | Default | Effect when `1` |
|---|---|---|
| `HAS_RAW_RECV_SCAN` | `1` | Enables the multi-SF / multi-channel passive sweep sub-feature on port 358. |
| `HAS_RADIO_DIAG_WINDOWED` | `1` | Enables the windowed RF diagnostics on port 363 (jamming detector, channel utilization). |
| `HAS_REPLAY_COUNTER` | `0` | Reserved. The XEdDSA replay counter currently lives in meshbot, not the firmware. |
| `HAS_RFFI_COUNTERMEASURES` | `1` | Compiles in port 365 RFFI countermeasures. Three runtime gates still guard application: regulatory ACK (opcode `0x05`), ENABLE (`0x01`), and a non-zero `dither_mask`. |
| `HAS_WIREGUARD` | unset → off | Compiles in the WireGuard client (port 359). Currently opted-in by `heltec_v4` and `tbeam-s3-core`; ESP32 only. |

Override on the command line for a one-off build:

```bash
pio run -e heltec-v3 -t upload \
  --project-conf="$(mktemp -t pio.XXXX.ini)" \
  -- -DHAS_WIREGUARD=1
```

For a permanent change to a board's default, edit the variant's
`platformio.ini`. Hardware-specific notes (WiFi-only modules require
ESP32, etc.) are summarised in [`boards/README.md`](boards/README.md).

## userPrefs.jsonc

[`userPrefs.jsonc`](userPrefs.jsonc) is a JSONC file of compile-time
preferences baked into the firmware image. Almost every entry is commented
out by default; uncomment to set a non-zero default for a freshly-flashed
device. Common uses:

- Channel defaults — `USERPREFS_CHANNEL_<N>_NAME` / `_PSK` / `_PRECISION`
- Region and modem preset — `USERPREFS_CONFIG_LORA_REGION`,
  `USERPREFS_LORACONFIG_MODEM_PRESET`
- Fixed GPS — `USERPREFS_FIXED_GPS_LAT` / `_LON` / `_ALT`
- WiFi / MQTT bootstrap — `USERPREFS_NETWORK_WIFI_*`, `USERPREFS_MQTT_*`
- OEM branding — `USERPREFS_OEM_*` (event firmware uses these alongside
  [`branding/`](branding/))
- Test toggles — `USERPREFS_UI_TEST_LOG` enables `Screen: frame N/M …` log
  lines used by the mcp-server `ui` test tier

The file is consumed by `bin/platformio-custom.py` at build time. Changes
require a rebuild.

## CI matrix and adding boards

`bin/generate_ci_matrix.py` regenerates the CI build matrix from the set of
variant `platformio.ini` envs. Run it after adding a new board JSON +
variant directory; commit the generated matrix file alongside the new
variant.

Full new-board recipe is in [`boards/README.md`](boards/README.md).

## Native unit tests

```bash
pio test -e native
```

Runs C++ unit tests against the host. Useful for protocol parsers,
crypto helpers, and other architecture-independent code. See
[`test/README.md`](test/README.md) for the test-suite layout and
hardware-in-the-loop suite.

## Common errors

- **`Region not selected`** at first boot — `USERPREFS_CONFIG_LORA_REGION`
  is unset and you didn't pick one over the wire. Either set the userPref
  or run `meshtastic --set lora.region <REGION>` after flashing.
- **`PSRAM not detected`** on ESP32-S3 boards — partition or `board_build`
  config is wrong; verify `board = <your board>` in the variant
  `platformio.ini` matches the JSON file in `boards/`.
- **`undefined reference to ...WireGuard...`** — building a non-WireGuard
  variant with WireGuard code paths included. Ensure `HAS_WIREGUARD`
  isn't being defined for boards whose variant doesn't pull in the
  WireGuard sources, or add the missing `lib_deps` to the variant.
- **`Invalid build matrix`** after adding a board — re-run
  `bin/generate_ci_matrix.py` and commit the result.

## Where to look next

- [`boards/README.md`](boards/README.md) — board JSONs, variant directories,
  hardware support matrix.
- [`PRIVATE_PORTS.md`](PRIVATE_PORTS.md) — wire format, opcodes, and threat
  model for every privacy port.
- [`mcp-server/README.md`](mcp-server/README.md) — hardware-in-the-loop
  test suite and AI-assisted workflows.
- [`AGENTS.md`](AGENTS.md) — quick reference for agent-driven contributors.
