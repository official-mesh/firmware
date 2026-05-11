<!--
SPDX-License-Identifier: CC-BY-SA-4.0
SPDX-FileCopyrightText: 2026 The Official Mesh Admin
-->

# Private Port Protocol Reference

This fork claims port numbers **350–367** within the Meshtastic private/unregistered range (256–511).
Port 357 is intentionally skipped — it is claimed downstream by meshbot for its remote hook
management proxy.  Port 358 (`RawRecvModule`) is the sole **promiscuous observer** module: when
enabled, it forwards every received frame (decrypted or not) to the connected host; all other
modules accept packets addressed directly to the local node only.
Configuration is persisted across reboots on ESP32 (Arduino `Preferences`) and NRF52 (binary flash file).

Port assignments and the capability-bitmap constants are defined in `src/mesh/PrivatePortnums.h`.

## Wire-format protocol version

The macro `PRIVATE_PROTO_VERSION` in `src/mesh/PrivatePortnums.h` (currently **1**) is the wire-format
version for this fork's private modules.  It is carried only in the `CapabilitiesModule` (port 350)
QUERY reply byte[1].  Per-module status replies do **not** carry a version slot — feature
negotiation happens via the capability bitmap below.  Clients MUST treat an unknown version as
"newer than supported" and degrade rather than misparse.

The `WireGuardControlModule` (port 359) carries its own internal `WG_CONFIG_VERSION` byte inside
the WireGuard config blob for config-struct evolution; that is unrelated to `PRIVATE_PROTO_VERSION`.
The `RawRecvModule` (port 358) observation packets carry `RAW_RECV_OBS_VERSION` in byte[0] of the
observation header for observation-format evolution; also distinct.

| Module | Version byte location |
|--------|-----------------------|
| CapabilitiesModule (350)    | QUERY reply byte[1] |
| WireGuardControlModule (359) | Status / config blob byte[0] (`WG_CONFIG_VERSION`) |
| RawRecvModule (358)         | Observation header byte[0] (`RAW_RECV_OBS_VERSION`) — separate evolution |
| every other private-port module | No slot — version is implicit; bump `PRIVATE_PROTO_VERSION` and ride through the Capabilities reply |

The version bumps when a reply's wire layout changes (fields appended, semantics changed). Adding a
new *command opcode* does not require a bump — clients that don't know the opcode simply don't send it.

---

## Port 350 — Capabilities (`CapabilitiesModule`)

Build-conditional capability discovery.  Replies with a bitmap telling the client which compile-
conditional private features are present in this firmware image, so UI can gray out unavailable
features (e.g. WireGuard on non-ESP32-S3 builds, MultiWifi on nRF52 builds) instead of sending
commands to silent ports and timing out.

Modules that this fork ships **unconditionally** are not in the bitmap — clients connected to a
build of this fork can assume their presence.  Always-present: `CapabilitiesModule`,
`PrivacyModeModule`, `RawSendModule`, `HopObfuscationModule`, `RebroadcastJitterModule`,
`OriginatorTxJitterModule`, `CoverTrafficModule`, `RawRecvModule`, `BlackoutModule`,
`HardwareInventoryModule`, `FskSideChannelModule`, `RadioDiagnosticsModule` (including the
windowed jamming/CU detector), `PriorityTxModule`, `RfFingerprintCountermeasuresModule`
(TX-gate compiled in by default), and `PanicButtonModule` (button hook is
ESP32 + screen only; the wire opcodes work everywhere).

### Commands

#### `0x01` QUERY
**Payload:** `[0x01]`

**Reply** (4 bytes):
```
byte[0]     = 0x01                  (QUERY response echo)
byte[1]     = PRIVATE_PROTO_VERSION (currently 1)
bytes[2..3] = capability bitmap u16 LE  (see CAP_BIT_* table below)
```

### Capability bitmap (16 bits available; bits 6–15 free for future conditional features)

| Bit | Macro                      | Sub-feature / Port             | Availability                       |
|----:|----------------------------|--------------------------------|------------------------------------|
|   0 | `CAP_BIT_MULTI_WIFI`       | port 356 — `MultiWifiModule`   | `ARCH_ESP32` only                  |
|   1 | `CAP_BIT_WIREGUARD_CONTROL`| port 359 — `WireGuardControlModule` | `ESP32-S3 + HAS_WIREGUARD`     |
|   2 | `CAP_BIT_RADIO_EUI`        | port-361 sub-feature `GET_RADIO_EUI` returns a value | LR1110 / LR1120 / LR1121 only   |
|   3 | `CAP_BIT_REPLAY_COUNTER`   | port-351 sub-feature: per-sender monotonic counter (A1) | `HAS_REPLAY_COUNTER`        |
|   4 | `CAP_BIT_RAW_RECV_SCAN`    | port-358 sub-feature: multi-SF passive scan (B1)        | `HAS_RAW_RECV_SCAN`         |
|   5 | `CAP_BIT_DUALBOOT_NET_OTA` | port 368 — `DualbootControlModule` | `MDB_DUALBOOT + MDB_NET_OTA_HEADLESS` |
| 6–15 | (free)                     | —                              | —                                  |

Sub-features pivot on the *parent port* — operators don't need a new control port; they discover
the sub-feature via the bitmap and then send the sub-feature opcode on the parent port.

---

## Port 351 — Privacy Mode (`PrivacyModeModule`)

Controls the node's privacy identity: randomized node number, display name, hardware model, PKC keypair, and MAC address.
Also configures hop-start obfuscation (making originated packets appear as relayed traffic).

All commands are single-byte or multi-byte payloads sent to portnum **351**.

### Remote control surfaces

The privacy identity can be enabled / disabled / rotated through:

* **BLE / serial PhoneAPI** — ToRadio framing into PrivacyModeModule on this port.
* **TCP protobuf API on 4403** — same protobuf path as BLE.  When the device is
  associated to a configured (trusted) WiFi network the API is reachable on the
  LAN; when associated to a scan-discovered open AP via the open-fallback path
  (see MultiWifiModule §356) the API is gated to source IPs inside the
  WireGuard tunnel subnet (see ServerAPI lockdown in `src/mesh/api/ServerAPI.cpp`).
* **Physical 5-click button** — on devices with a multi-click-capable user
  button (T-Beam, Heltec, T1000-E ESP32 builds).

There is **no HTTP control plane** for privacy identity, and there is no plan
to add one — every request that reached an HTTP/HTTPS endpoint would either
be unauthenticated (a back door for any caller on the LAN of a trusted-AP
build) or require an auth subsystem the firmware does not have.

### Commands

#### `0x01` ENABLE
Enable privacy mode.  Backs up the current keypair, marks privacy active, and schedules a reboot in 3 s.
No reply.  Has no effect if already enabled.

#### `0x02` DISABLE
Disable privacy mode.  Restores the original keypair and schedules a reboot in 3 s.
No reply.  Has no effect if already disabled.

#### `0x03` ROTATE
Rotate to a new random identity without rebooting.  Requires privacy mode active.

Generates a new random node number, display names, hardware model, PKC keypair, and MAC address.
The new MAC and hardware model are persisted to flash so they survive a reboot.
The NodeInfo broadcast is rescheduled to a random time within the broadcast interval to avoid
timing correlation between the rotation event and the first announcement.

**Reply** (12 bytes, sent to phone):
```
byte[0]    = 0x03
bytes[1-4] = new node number (little-endian uint32)
bytes[5-10]= new MAC address (6 bytes)
byte[11]   = new hw_model (meshtastic_HardwareModel enum value)
```

#### `0x04` STATUS
Query current state.  Returns a complete snapshot of the active privacy identity.

**Reply** (12 bytes, sent to phone):
```
byte[0]    = enabled: 1 or disabled: 0
bytes[1-4] = current node number (little-endian uint32)
bytes[5-10]= current MAC address (6 bytes)
byte[11]   = current hw_model (meshtastic_HardwareModel enum value)
```

#### `0x05` SET_IDENTITY
Assume a fully specified identity: node number, PKC keypair, hardware model, display names, and MAC address.
Intended for **alias shifting** — pre-created ghost identities can be loaded onto a node from a
client-side bullpen, then transferred to another node or retired, to mitigate triangulation.

Requires privacy mode active.  All fields have fallback behaviour when zeroed.

**Payload** (121 bytes full; 115-byte legacy payloads are accepted — MAC auto-generated if absent):
```
byte   0      : 0x05
bytes  1-4    : node number (little-endian uint32); 0 → generate random
bytes  5-36   : private key (32 bytes);  all-zero → generate random keypair
bytes  37-68  : public key  (32 bytes);  all-zero → generate random keypair
byte   69     : hw_model (meshtastic_HardwareModel enum value); 0 → generate random
bytes  70-109 : long_name  (40 bytes, null-terminated); all-zero → derive from node num ("Meshtastic xxxx")
bytes  110-114: short_name  (5 bytes, null-terminated); all-zero → derive from node num ("xxxx")
bytes  115-120: MAC address  (6 bytes); all-zero or absent → generate random locally-administered unicast
```

Both key halves must be non-zero to use a supplied keypair; if either is all-zero a fresh keypair is
generated instead.

The full identity (node number, hw_model, keypair, names if custom, and MAC) is persisted to flash so it
survives a reboot.

**Reply** (12 bytes, sent to phone):
```
byte[0]    = 0x05
bytes[1-4] = new node number (little-endian uint32)
bytes[5-10]= new MAC address (6 bytes)
byte[11]   = new hw_model (meshtastic_HardwareModel enum value)
```

#### `0x06` SET_HOP_WEIGHTS
Configure the probability distribution used to select how many apparent hops to consume on
originated packets (see hop-start obfuscation below).

**Payload** (5 bytes):
```
byte[0]   = 0x06
byte[1]   = weight for 0 hops consumed (appear as originator)
byte[2]   = weight for 1 hop  consumed
byte[3]   = weight for 2 hops consumed
byte[4]   = weight for 3 hops consumed
```

Weights are relative (not percentages).  All-zero is rejected.  Changes take effect immediately
and are persisted to flash.  No reply is sent.

**Default weights:** `[5, 65, 22, 8]`
(~5% originator, ~65% looks 1-hop away, ~22% looks 2-hops away, ~8% looks 3-hops away)

#### `0x07` SET_RELAY_ATTRIBUTION_WINDOW
Configure the time window used to build the relay-attribution pool (see relay-attribution
randomisation below).  When privacy mode is active and this node originates a packet, `relay_node`
is replaced with a value sampled from nodes heard within this window, breaking per-packet
originator attribution.

**Payload** (3 bytes):
```
byte[0]    = 0x07
bytes[1-2] = window_secs (little-endian uint16; 0 = disable relay-attribution randomisation)
```

**Reply** (3 bytes, sent to phone):
```
byte[0]    = 0x07
bytes[1-2] = window_secs actually applied (little-endian uint16; echoes the request)
```

Changes take effect immediately and are persisted to flash.

**Default:** 3600 s (1 hour).  Maximum: 65535 s (~18.2 h).

### Hop-start obfuscation

When privacy mode is active, each packet originated by this node samples from the hop-weight table
to decide an `apparent_hops_consumed` offset (0–3).  If the offset is non-zero:

```
hop_start = hop_limit + offset   (capped at 7; hop_limit trimmed if needed)
```

`hop_start == hop_limit` means zero hops used — i.e., the receiver can tell this is the origin.
By setting `hop_start > hop_limit` the packet appears to have already been relayed, hiding that
this node is the originator.  The probabilistic distribution prevents "always one hop away" from
becoming its own fingerprint.

### Relay-attribution randomisation

When privacy mode is active and the relay-attribution window is non-zero, each packet originated
by this node has its `relay_node` field replaced with a value sampled uniformly at random from
the low bytes of nodes heard within the attribution window.  This breaks per-packet originator
attribution via the plaintext `relay_node` header byte.

The sampling pool excludes this node's own low byte and, during the 10-minute post-rotation grace
window, the previous identity's low byte.  If the pool is empty the field is left unchanged.

Each originated packet draws independently — a stable fake value would introduce its own
per-session correlation vector.  Port 353 (`HopObfuscationModule`) provides the complementary
protection for **relayed** packets.

---

## Port 352 — Raw Frame Injection (`RawSendModule`)

Bypasses normal packet processing and hands a fully-constructed Meshtastic wire frame directly
to the radio TX queue.  The caller controls every header field.  Duty-cycle enforcement and
re-encryption are skipped.

**Payload layout:**
```
bytes  0-3  : destination NodeNum  (little-endian uint32)
bytes  4-7  : source NodeNum       (little-endian uint32, must be non-zero)
bytes  8-11 : packet ID            (little-endian uint32)
byte   12   : flags
                bits [2:0] = hop_limit
                bit  [3]   = want_ack
                bit  [4]   = via_mqtt
                bits [7:5] = hop_start
byte   13   : channel hash
byte   14   : next_hop   (low byte of next-hop NodeNum)
byte   15   : relay_node (low byte of relaying NodeNum)
bytes  16-N : encrypted / raw body (0–240 bytes)
```

The LoRa radio always appends its own CRC; it cannot be suppressed from software.

No reply is sent.

---

## Port 353 — Hop Obfuscation (`HopObfuscationModule`)

Adds probabilistic noise to the `hop_limit` field on **relayed** packets to defeat hop-distance
triangulation attacks.  On each rebroadcast a single random draw determines the delta applied:

| Outcome | Probability | Effect |
|---------|-------------|--------|
| Free hop | `free_hop_chance` % | `hop_limit` not decremented |
| Double hop | `double_hop_chance` % | `hop_limit` decremented twice |
| Normal | remaining % | `hop_limit` decremented once |

Constraint: `free_hop_chance + double_hop_chance <= 100`.

Defaults: `free_hop_chance = 20`, `double_hop_chance = 10`.

Also randomizes `relay_node` on relayed packets so listeners cannot fingerprint this node as
a specific relay.

### Commands

#### `0x01` ENABLE / `0x02` DISABLE
Toggle the module.  No reply.

#### `0x03` SET_PARAMS
**Payload** (3 bytes):
```
byte[0] = 0x03
byte[1] = free_hop_chance  (0-100)
byte[2] = double_hop_chance (0-100)
```
Rejected if sum > 100.  No reply.

#### `0x04` STATUS
**Reply** (3 bytes, sent to phone):
```
byte[0] = enabled: 1 or disabled: 0
byte[1] = free_hop_chance  (0-100)
byte[2] = double_hop_chance (0-100)
```

---

## Port 354 — Rebroadcast Jitter (`RebroadcastJitterModule`)

Adds a uniform random timing offset to packet rebroadcasts to defeat relay-confirmation attacks
that rely on transmission-time correlation across synchronized receivers.

Each rebroadcast is delayed by a random value in `[-jitter_ms, +jitter_ms]` (minimum floor 5 ms).

Default: `jitter_ms = 50` (±50 ms).

### Commands

#### `0x01` ENABLE / `0x02` DISABLE
Toggle the module.  No reply.

#### `0x03` SET_PARAMS
**Payload** (2 bytes):
```
byte[0] = 0x03
byte[1] = jitter_ms (0-255)
```
No reply.

#### `0x04` STATUS
**Reply** (2 bytes, sent to phone):
```
byte[0] = enabled: 1 or disabled: 0
byte[1] = jitter_ms (0-255)
```

---

## Port 355 — Cover Traffic (`CoverTrafficModule`)

Periodically broadcasts encrypted dummy packets to raise the noise floor against traffic-analysis
attacks.  Packets carry a random payload (4–32 bytes) on portnum 355.  Nodes running this firmware
silently discard them; stock Meshtastic nodes see an unknown portnum and discard without side effects.
From the radio layer the packets are indistinguishable from real mesh traffic.

The inter-packet interval is randomized ±20% around the configured value to avoid a periodic
transmission fingerprint.

Default: one packet every 300 s (5 minutes).  Minimum: 5 s.

### Commands

#### `0x01` ENABLE / `0x02` DISABLE
Toggle the module.  No reply.

#### `0x03` SET_PARAMS
**Payload** (3 bytes):
```
byte[0]   = 0x03
bytes[1-2] = interval_secs (little-endian uint16, minimum 5)
```
No reply.

#### `0x04` STATUS
**Reply** (3 bytes, sent to phone):
```
byte[0]    = enabled: 1 or disabled: 0
bytes[1-2] = interval_secs (little-endian uint16)
```

---

## Port 356 — Multi-WiFi Fallback (`MultiWifiModule`) — ESP32 only

Manages up to 3 additional fallback WiFi networks stored in ESP32 NVS (Preferences namespace
`"wifi_nets"`).  The primary SSID/PSK in `config.network` is always slot 0 (highest priority)
and is never modified by this module.  Extra networks fill slots 1–3 in insertion order.

On connection loss the device retries networks in strict priority order (slot 0 first), spending
up to 15 seconds on each before advancing to the next.  PSKs are write-only and never returned
in replies.

### Commands

#### `0x01` ADD_NETWORK
Add a fallback network.  Networks fill the next free slot (1–3).

**Payload** (99 bytes):
```
byte[0]      = 0x01
bytes[1-33]  = ssid (null-terminated, max 32 chars)
bytes[34-98] = psk  (null-terminated, max 64 chars; all-zero = open network)
```
**Reply** (3 bytes, sent to phone):
```
byte[0] = 0x01
byte[1] = assigned slot index (1–3), or 0xFF if all slots are full
byte[2] = total extra count after operation (0–3)
```

#### `0x02` REMOVE_NETWORK
Remove a fallback network by slot index.  Remaining entries compact down.

**Payload** (2 bytes):
```
byte[0] = 0x02
byte[1] = slot index (1–3)
```
No reply.

#### `0x03` LIST_NETWORKS
List all configured SSIDs.  PSKs are never included.

**Reply** (134 bytes, sent to phone):
```
byte[0]       = 0x03
byte[1]       = total count (1 primary + N extras; always ≥ 1)
bytes[2-34]   = slot 0: primary SSID (33 bytes, null-padded)
bytes[35-67]  = slot 1: extra SSID or all-zero if unused
bytes[68-100] = slot 2: extra SSID or all-zero if unused
bytes[101-133]= slot 3: extra SSID or all-zero if unused
```

#### `0x04` STATUS
Query current WiFi connection state.

**Reply** (5 bytes, sent to phone):
```
byte[0] = 0x04
byte[1] = connected: 1 or disconnected: 0
byte[2] = active slot index (0 = primary, 1–3 = extra, 0xFF = none/unknown)
byte[3] = RSSI as int8 (dBm); 0 if disconnected
byte[4] = open_fallback_enabled: 1 or 0 (see SET_OPEN_FALLBACK below)
```

Pre-open-fallback firmware sent only the first 4 bytes; clients should accept
either length and treat a 4-byte reply as `open_fallback_enabled` unknown.

#### `0x05` CLEAR_ALL
Remove all extra networks (slots 1–3).  The primary slot 0 is unaffected.

**Payload**: `[0x05]`.  No reply.

#### `0x06` SET_OPEN_FALLBACK
Toggle the open-AP fallback opt-in.  When enabled, after several consecutive
failures to associate to any of the configured slots (slot 0 + extras), the
device scans for nearby open (no-PSK) APs and joins the strongest one not
on the runtime deny-list.  Persisted in NVS; default off.

Open-fallback is gated on a configured WireGuard tunnel with `default_route`
set: the firmware refuses to arm the fallback unless WG is configured, and
the WiFi side enforces a strict lockdown (no plaintext egress) until the WG
handshake completes within the watchdog deadline.  If the handshake misses
the deadline the BSSID is deny-listed and the scanner re-arms.

**Payload** (2 bytes):
```
byte[0] = 0x06
byte[1] = enabled (1 / 0)
```

No reply.

#### `0x07` GET_OPEN_FALLBACK
Query the persisted open-fallback opt-in flag without going through STATUS.

**Payload:** `[0x07]`

**Reply** (2 bytes, sent to phone):
```
byte[0] = 0x07
byte[1] = enabled (1 / 0)
```

---

## Implicit privacy-mode behaviours (no port required)

These activate automatically when privacy mode is enabled; they require no explicit port command.

| Behaviour | Description |
|-----------|-------------|
| Traceroute suppression | Traceroute requests received while privacy mode is active are silently dropped. |
| Position reply suppression | This node will not respond to position requests. Periodic position broadcasts via `runOnce()` are unaffected. |
| Waypoint blocking | Outbound waypoint packets from the phone are blocked before reaching the radio. |
| RangeTest suppression | The RangeTest sender is suppressed while privacy mode is active. |
| Terminal relay suppression | Packets with `hop_limit == 0` are not relayed (avoids revealing proximity to destination). |
| Fake battery telemetry | Battery level and voltage in device telemetry are replaced with stable but uncorrelated values derived from the current node number. |
| Fake uptime | Reported uptime has a random offset added (re-randomized on each identity rotation) to break uptime-based correlation. |
| `want_ack` uniformity | Every originated unicast carries `want_ack = 1` on the wire regardless of what the app requested. The cleartext flags byte no longer reveals whether the originator asked for reliable delivery. Originator-side retransmission state is unchanged (it was already decided upstream by `ReliableRouter::send` before the bit is forced); the only runtime effect is that the destination always ACKs unicasts from this node. Broadcasts already had `want_ack` stripped unconditionally and are unaffected. |
| NAK-code uniformity | Every on-air NAK we emit (via `Router::sendAckNak`) gets its `error_reason` replaced with a uniform random sample from a curated plausible-everywhere subset: `NO_ROUTE`, `GOT_NAK`, `TIMEOUT`, `MAX_RETRANSMIT`, `NO_RESPONSE`, `DUTY_CYCLE_LIMIT`, `NO_CHANNEL`. The original codes leaked local state — PKI failures, channel mismatches, retx exhaustion — to anyone who could decrypt our channel. Success ACKs (`err == NONE`) are not masked: their semantics are required for `request_id` / `reply_id` matching. The sender of a failed delivery learns it failed but not why; the receiver still knows internally what went wrong, only the wire signal is degraded. The subset is identical on every node running this firmware, so an observer cannot infer which node emitted a given masked NAK from the code alone. |

---

## Port 358 — Raw Frame Observation (`RawRecvModule` + `RawRecvControlModule`)

When enabled, every received `MeshPacket` — decoded *or* still-encrypted — is copied into a
phone-bound packet on port **358** whose decoded payload is a fixed-layout observation blob.
Observations ride the existing FromRadio pipe (serial/BLE/TCP) and are never re-transmitted to
the mesh or stored in the on-device message history.

Locally-originated packets (`from == 0`, from phone) and packets we ourselves sent
(`mp.from == getNodeNum()` or within a post-rotation grace window) are filtered out before
forwarding.  Bodies longer than the Data payload cap are truncated (the on-air header metadata is
still delivered).

This replaces and obsoletes the previous ESP32-only "promiscuous mode" that brute-forced simple
PSK indices on-device and routed hits to a synthetic `unknown` channel.  The PSK search now
happens off-device (see meshbot `raw_observe.py`), which is faster, testable, and doesn't require
a fake channel.

### Control commands

Commands are single-byte payloads sent to portnum **358** addressed to the local node.

#### `0x01` ENABLE
Persist `rawRecvEnabled = true`.  No reply.  Takes effect immediately (observation stream starts).

#### `0x02` DISABLE
Persist `rawRecvEnabled = false`.  No reply.

#### `0x04` STATUS
**Reply** (2 bytes, sent to phone):
```
byte[0] = enabled (1 or 0)
byte[1] = observation format version (`RAW_RECV_OBS_VERSION`, currently 0x02)
```

#### `0x05` SCAN  *(B1 — `HAS_RAW_RECV_SCAN`, `CAP_BIT_RAW_RECV_SCAN`)*

Drive the radio through a sequence of (`cf_hz`, `sf`, `bw_khz`) slots,
dwelling on each for `dwell_ms`.  Observations stream as usual on port
358 — the operator sees frames from every slot in the same SQLite
table, so `/inspect_event`, `/grep_captures`, `/anomaly_report` work
across the whole sweep.

While the scan is running:

- The radio is OFF the operator's configured channel; the mesh stack
  cannot send or receive normal traffic.
- BlackoutModule's runtime mute is engaged for the scan's duration so
  any user-originated TX is dropped at the gate (defence-in-depth on
  top of the radio simply being elsewhere).
- A subsequent SCAN command before the current scan completes is
  refused with a SCAN_STATUS reply rather than queued.

**Payload:**
```
byte[0]                          = 0x05
byte[1]                          = slot_count (u8, ≤ 16)
slot_count × 9 bytes:
  bytes[0..3]  cf_hz   (u32 LE)  carrier frequency in hertz
  byte [4]     sf      (u8)      LoRa spreading factor (7..12)
  bytes[5..6]  bw_khz  (u16 LE)  bandwidth in kHz (typically 125 / 250 / 500)
  bytes[7..8]  dwell_ms(u16 LE)  dwell time in ms (clamped ≥ 50)
```

**Reply** = SCAN_STATUS (`0x06`) format below, sent immediately as an
ack.  Subsequent SCAN_STATUS reports the running state; the operator
polls or waits for the firmware to wrap up.

#### `0x06` SCAN_STATUS  *(B1 — `HAS_RAW_RECV_SCAN`)*

Query (or auto-emitted) status of the multi-SF scan thread.

**Reply** (4 bytes, sent to phone):
```
byte[0] = 0x06
byte[1] = scanning  (1 or 0)
byte[2] = current_slot   (u8, 0-based; 0 if not running)
byte[3] = total_slots    (u8)
```

#### `0x07` SCAN_ABORT  *(B1 — `HAS_RAW_RECV_SCAN`)*

Stop the running scan (if any), restore the operator's configured
channel via the radio's `scanEnd()` virtual, and release the
BlackoutModule runtime mute.

**Reply** = SCAN_STATUS (`0x06`).

### Observation payload format

Emitted on port **358** whenever a frame is heard and observation is enabled.  All multi-byte
integers are **little-endian**.  v2 header is fixed at 49 bytes; body is capped so `49 + body_len`
fits the 240-byte Data payload.

```
Off Sz  Field
 0  1   version              (0x02 — v2; firmware no longer emits 0x01)
 1  1   obs_flags            bit 0 = body_is_plaintext (body is a plaintext Data protobuf,
                                     not ciphertext — firmware already decrypted)
                             bit 1 = pki_encrypted     (original packet was PKC-encrypted)
                             bit 2 = decode_succeeded  (firmware decoded the Data protobuf OK)
                             bits 3-7 reserved
 2  4   orig_from NodeNum    (u32)
 6  4   orig_to   NodeNum    (u32)
10  4   orig_id   PacketId   (u32)
14  1   orig_on_air_flags    (hop_limit | want_ack | via_mqtt | hop_start — as on air)
15  1   channel_hash         (as heard)
16  1   next_hop             (low byte of next-hop nodenum)
17  1   relay_node           (low byte of last relay's nodenum)
18  1   rx_snr_q4            (int8; SNR * 4 clamped)
19  1   rx_rssi_dbm          (int8; RSSI clamped)
20  4   rx_time_unix         (u32; firmware rx_time — seconds since epoch, best-effort)
24  4   rx_millis            (u32; free-running millis() at rx for sub-second ordering)
28  2   body_len             (u16)
30  2   ext_flags            (u16; bitfield — see below; clear bit ⇒ field below is unset/NULL)
32  4   cfo_hz               (i32; carrier frequency offset, Hz signed; valid iff bit 0)
36  1   sf                   (u8;  LoRa spreading factor 5..12; valid iff bit 1)
37  4   bw_hz                (u32; LoRa bandwidth in Hz; valid iff bit 1)
41  1   cr                   (u8;  coding rate denom 5..8 → 4/5..4/8; valid iff bit 1)
42  4   freq_hz              (u32; center frequency in Hz; valid iff bit 1)
46  2   preamble_len         (u16; symbols; valid iff bit 2 and nonzero)
48  1   noise_floor_dbm      (i8;  ambient noise floor; INT8_MIN if invalid; valid iff bit 3)
49 ...  body                 (raw encrypted body, or plaintext Data protobuf if obs_flags bit 0 set)
```

`ext_flags` bits:

```
bit 0  CFO_VALID
bit 1  MODEM_CONFIG_VALID  (sf, bw_hz, cr, freq_hz)
bit 2  PREAMBLE_VALID
bit 3  NOISE_FLOOR_VALID
bits 4..15  reserved (must be 0)
```

The host treats each tail field as nullable — a clear bit lands as NULL in the database, so a
build that reads CFO but not noise floor (e.g. all SX126x boards today) cleanly persists the
fields it does have without misreporting the others.

Observation packets themselves start with the version byte `0x02`; the control module rejects any
port-358 payload whose first byte matches the version + whose length ≥ header size, so an
observation echoed back by a misbehaving host will not silently toggle the enable flag.  v1
observations (header byte `0x01`, length ≥ 32) are also rejected for the same reason: an older
host build round-tripping a v1 capture must not flip the enable flag either.

### Persistence

- **NRF52:** `PrivacyStateBin.rawRecvEnabled` in `/prefs/privacy.dat` (version bumped to 5).
  Older files load cleanly with the new field zero-initialised.
- **ESP32:** `Preferences` key `rawRecv` (bool) in namespace `meshtastic`.
- Default: disabled.  Survives reboots on both platforms.

### Non-goals

- No RF airtime is consumed by observation — `sendToPhone()` is the only emission path.
- No on-device decryption beyond what Meshtastic's normal channel-matching already performs.
  Undecryptable bodies are forwarded as ciphertext for off-device analysis.
- No frame-level dedup or correlation — that is handled off-device.

---

## Port 360 — Blackout / Radio-Silent Mode (`BlackoutModule`)

Suppresses every outbound LoRa packet — own-traffic (NodeInfo, position, telemetry,
neighbour-info, user text) and routed rebroadcasts — at the `RadioLibInterface::send()`
TX gate.  RX is untouched: the radio keeps listening, packets still flow up to the
connected host, and the promiscuous observer (port 358) keeps working.

Paired with the meshbot `/blackout` command.  Meshbot's host-side gate already
silences meshbot-originated TX; this module closes the gap for firmware beacons and
routed rebroadcasts that the host never sees.

Two intensities:

- **Runtime** (default): flips a RAM flag; a reboot returns the device to its
  persisted state.  Use when you want silent operation now but expect to return
  to normal ops after next reboot.
- **Sticky**: same plus persist to NVS so the device boots silent.  Cleared only
  by an explicit DISABLE with sticky=1.

### Commands

#### `0x01` ENABLE
**Payload** (1–2 bytes):
```
byte[0] = 0x01
byte[1] = sticky (0 = runtime-only, 1 = persist to NVS)
```
Single-byte form is accepted and treated as `sticky=0`.  No reply.

#### `0x02` DISABLE
**Payload** (1–2 bytes):
```
byte[0] = 0x02
byte[1] = sticky (0 = runtime-only — persisted flag untouched,
                  1 = also clear persisted flag so the device boots unmuted)
```
Single-byte form is accepted and treated as `sticky=0`.  No reply.

#### `0x04` STATUS
**Reply** (2 bytes, sent to phone):
```
byte[0] = enabled (1 or 0)
byte[1] = sticky  (1 if persisted to NVS, else 0)
```

### Persistence

- **ESP32:** `Preferences` key `blackout` (bool) in namespace `meshtastic`.
  Present ⇒ boot into blackout.  Cleared by `DISABLE sticky=1`.
- **NRF52:** `/prefs/blackout.dat` holds a single `BlackoutStateBin` record
  (`magic='BLKT'`, `version=1`, `enabled`).  Removed by `DISABLE sticky=1`.
- Default: disabled.  Survives reboots on both platforms when sticky is set.

### Interactions

- **Does not affect RX.** Inbound frames continue to be decoded and delivered
  to the host; port 358 observations keep streaming if enabled.
- **Does not touch `RadioInterface::disabled`.** That flag gates both RX and TX;
  blackout is TX-only.
- **Does not rewrite duty-cycle / airtime counters.** Dropped packets don't
  consume airtime (they never leave the TX queue), so `channel_utilization` and
  `air_util_tx` simply go idle while blackout is active.

---

## Port 361 — Hardware Inventory (`HardwareInventoryModule`)

Surfaces the device's immutable factory identifiers for owner-side asset
inventory.  Local-only: replies are sent via `sendToPhone`, never broadcast on
the mesh, and the module rejects any packet not addressed to this node.

The **MCU OTP UID** is the canonical inventory key on every platform — read
directly from the silicon (eFuse on ESP32, FICR DEVICEID on nRF52,
unique-board-id on RP2040, HAL UID on STM32WL) and unaffected by PrivacyMode
runtime-MAC rewrite.  See `src/platform/PlatformUID.h`.

The **radio chipEUI** is a supplementary accessor on LR11x0-family radios
(LR1110 / LR1120 / LR1121).  It is auxiliary info you can record alongside
the MCU UID, never the primary key.  Clients should consult the
CapabilitiesModule (port 350) bit `CAP_BIT_RADIO_EUI` before issuing this
command — on builds without an LR11x0 radio the reply has `width_bytes == 0`
and no body.

No cryptographic attestation: replies contain raw factory bytes.  The goal is
stable identity for the owner's records, not unforgeable proof of identity.

### Per-platform MCU UID widths

| Platform        | Source                           | Width  |
|-----------------|----------------------------------|--------|
| ESP32 (all)     | `esp_efuse_mac_get_default()` (or `esp_base_mac_addr_get` on ESP32-C6 with 802.15.4) | 6 bytes (48-bit) |
| nRF52840        | `NRF_FICR->DEVICEID[0..1]` (FICR) | 8 bytes (64-bit)  |
| RP2040 / RP2350 | `pico_get_unique_board_id()`      | 8 bytes (64-bit)  |
| STM32WL         | `HAL_GetUIDw0/1/2()`              | 12 bytes (96-bit) |
| Portduino       | (no surface)                      | 0 bytes           |

Bytes are returned in big-endian / MSB-first order so the value reads
naturally as a hex string.

### Commands

#### `0x01` GET_INVENTORY_ID
Read the canonical inventory ID — the MCU's OTP UID.

**Payload:** `[0x01]`

**Reply** (variable, sent to phone):
```
byte[0]            = 0x01           (echoes command opcode)
byte[1]            = width_bytes    (0 / 6 / 8 / 12)
bytes[2 .. 1+w]    = uid bytes (big-endian)
```

A platform with no immutable surface (Portduino) replies with
`width_bytes == 0` and no body.

#### `0x02` GET_RADIO_EUI
Read the radio chipEUI on LR11x0-family builds.  Supplementary accessor.

**Payload:** `[0x02]`

**Reply** (2 or 10 bytes, sent to phone):
```
byte[0]            = 0x02           (echoes command opcode)
byte[1]            = width_bytes    (0 on non-LR11x0, 8 on LR11x0)
bytes[2..9]        = eui bytes (only present when width_bytes == 8)
```

### Persistence

None — values are read directly from silicon on every query.  No state to
persist; nothing to load at boot.

### Interactions with PrivacyMode

PrivacyMode (port 351) rotates the runtime MAC, node number, hardware model,
and PKC keypair.  None of those touch the OTP fuses or the radio chipEUI, so
the inventory ID and radio EUI returned by this module remain stable across
identity rotations.  This is the design intent: inventory is the
owner's-records anchor that survives any privacy-side identity churn.

---

## Port 362 — FSK Side Channel (`FskSideChannelModule`)

A bidirectional GFSK air interface for off-mesh communication with cooperating
peers.  Both SX1262 and LR1110 multi-modem radios support it via RadioLib's
shared `beginFSK` / `beginGFSK` + `transmit` / `startReceive` paths.  Cross-chip
interop just works as long as both ends agree on bitrate / deviation / RX
bandwidth / sync word.

**Mode-exclusivity (must read).**  These chips are single-PHY: while the radio
is in GFSK mode, **no LoRa packets flow** — no rebroadcast, no own traffic, no
RX from the mesh.  Each `SEND` and `LISTEN` call switches the radio to FSK
synchronously, performs the operation, and restores LoRa receive before
replying to the host.  `SEND` outage is comparable to a normal LoRa TX (a few
hundred ms for a small frame at 4.8 kbps).  `LISTEN` outage is the full
configured timeout window.  Design caller-side scheduling accordingly; for
sustained side-channel use, alternate short LISTEN windows with normal mesh
operation.

Local-only: replies and received-frame deliveries go to the connected host via
`sendToPhone`, never on the air, and the module rejects any packet not
addressed to this node.

### FskParams (32 bytes, packed, little-endian)

The CONFIGURE command and the on-disk wire form share this layout:

```
Off Sz  Field
 0  4   freqHz         (u32; 0 = use the LoRa-config carrier)
 4  4   bitrateBps     (u32; 600 .. 300000)
 8  4   freqDevHz      (u32; 0 .. 200000)
12  4   rxBwHz         (u32; must match a discrete RadioLib step)
16  2   preambleBits   (u16; 1 .. 65535)
18  1   powerDbm       (i8; chip-clamped)
19  1   syncWordLen    (u8; 1 .. 8)
20  8   syncWord       (8 bytes; only first syncWordLen are significant)
28  1   flags          (bit0 = whitening, bit1 = CRC, bits 2..7 reserved)
29  3   reserved       (zero)
```

If no CONFIGURE has been sent, the module uses RadioLib defaults:
4.8 kbps, 5 kHz deviation, 156.2 kHz RX bandwidth, 16-bit preamble, +10 dBm,
sync word `0x12 0xAD`, no whitening, no CRC.

### Commands

#### `0x01` CONFIGURE
Store FSK params for use by subsequent SEND / LISTEN calls.  The radio stays
in LoRa; no mode switch happens until SEND or LISTEN.

**Payload** (33 bytes): `[0x01, FskParams (32 bytes)]`

**Reply** (2 bytes, sent to phone):
```
byte[0] = 0x01
byte[1] = ok               (1 = stored, 0 = invalid params)
```

#### `0x02` SEND
Switch the radio to FSK with the current params, transmit the payload, and
return to LoRa.  Blocks the main loop for the duration of the transmission.

**Payload** (1 + len bytes): `[0x02, frame bytes...]`  (frame up to ~239 bytes)

**Reply** (7 bytes, sent to phone):
```
byte[0]      = 0x02
byte[1]      = ok          (1 = transmitted, 0 = error)
byte[2]      = err_code    (RadioLib err cast to u8; 0 on success)
bytes[3..6]  = airtime_ms  (u32 LE — mode switch + TX + restore wall-clock)
```

#### `0x03` LISTEN
Open a receive window in FSK mode.  Each frame is delivered as its own
port-362 packet to the host.  The window terminates on timeout, on
`max_frames` received, or on hard error.  After the window the radio is
restored to LoRa and a final `0x83` summary packet is emitted.

**Payload** (4 bytes):
```
byte[0]     = 0x03
bytes[1..2] = timeout_ms (u16 LE; 0 → 1 ms probe)
byte[3]     = max_frames (u8; 0 = no cap)
```

**Per-frame delivery** (3 + len bytes):
```
byte[0]     = 0x03                  (FSK_RX_FRAME_REPLY echo)
byte[1]     = rssi_dbm  (int8)
byte[2]     = frame_len (u8)
bytes[3..N] = frame bytes
```

**Window-done summary** (4 bytes):
```
byte[0]     = 0x83                  (FSK_RX_DONE_REPLY)
byte[1]     = err_code  (0 = clean exit / timeout, else RadioLib err)
bytes[2..3] = frames_received (u16 LE)
```

#### `0x04` STATUS
Query module state.

**Reply** (11 bytes):
```
byte[0]       = 0x04
byte[1]       = current_mode  (0 = LoRa, 1 = FSK active)
bytes[2..5]   = frames_rx since boot (u32 LE)
bytes[6..9]   = frames_tx since boot (u32 LE)
byte[10]      = configured    (1 if CONFIGURE has run, 0 if defaults)
```

#### `0x05` SET_SCHEDULE
Install / update the periodic FSK rendezvous schedule.  When `enabled = 1`,
the module wakes on its own at every slot boundary, switches to FSK, drains
pending TX (mode allowing), receives for the rest of the slot (mode
allowing), and returns to LoRa.

Slots are anchored to mesh wall-clock time
(`getValidTime(RTCQualityFromNet)`): a slot fires whenever
`now_secs % period_secs == phase_offset_secs`.  Both ends of a coalition
configure matching `(period, phase_offset, slot_duration)` and converge in
FSK at the same epoch second without per-cycle host coordination.

Examples:
- top + bottom of every hour, 5 s slot:
  `period_secs=1800`, `phase_offset_secs=0`, `slot_duration_ms=5000`
- top of every hour:
  `period_secs=3600`, `phase_offset_secs=0`, `slot_duration_ms=5000`
- every minute, 1 s slot:
  `period_secs=60`, `phase_offset_secs=0`, `slot_duration_ms=1000`

Default state on boot: **disabled**.  Schedule is RAM-only — re-issue
SET_SCHEDULE on each boot if you want autonomous behaviour.

**Payload** (9 bytes):
```
byte[0]      = 0x05
bytes[1..2]  = period_secs       (u16 LE; 0 disables the schedule)
bytes[3..4]  = slot_duration_ms  (u16 LE; recommend ≥ 1000)
bytes[5..6]  = phase_offset_secs (u16 LE; 0 ≤ offset < period)
byte[7]      = mode              (0=RX, 1=TX_IF_PENDING, 2=BOTH)
byte[8]      = enabled           (1 / 0)
```

**Reply** (2 bytes):
```
byte[0] = 0x05
byte[1] = ok (1 = stored, 0 = invalid)
```

#### `0x06` GET_SCHEDULE
Query the current schedule and live counters.

**Reply** (11 bytes):
```
byte[0]      = 0x06
bytes[1..2]  = period_secs        (u16 LE)
bytes[3..4]  = slot_duration_ms   (u16 LE)
bytes[5..6]  = phase_offset_secs  (u16 LE)
byte[7]      = mode
byte[8]      = enabled            (1 / 0)
byte[9]      = currently_in_slot  (1 if right now in an FSK op)
byte[10]     = tx_queue_depth     (current pending count, 0..4)
```

#### `0x07` ENQUEUE_TX
Append a frame to the in-RAM TX queue (max 4 frames × 240 bytes).
At the next eligible scheduled slot the module dequeues frames and
transmits them in FIFO order, in the slot's TX phase, until either
the queue empties or the slot expires.

**Payload** (1 + len bytes): `[0x07, frame bytes...]`

**Reply** (3 bytes):
```
byte[0] = 0x07
byte[1] = ok (1 = enqueued, 0 = full or empty)
byte[2] = queue_depth_after (0..4)
```

#### `0x08` CLEAR_QUEUE
Drop all pending TX frames.

**Payload:** `[0x08]`

**Reply** (2 bytes):
```
byte[0] = 0x08
byte[1] = previous_queue_depth (informational)
```

#### `0x09` SET_COALITION
Install / clear the coalition-secret offset derivation.

When `enabled = 1` *and* a non-zero key is loaded, the static
`phase_offset_secs` from SET_SCHEDULE is replaced at slot-check time by:

```
offset = SHA256(key || window) mod period_secs
window = floor(now_secs / rotation_window_secs)
```

All coalition members share the 32-byte `key` out of band, see the same
`now_secs` (mesh time sync), and therefore compute identical offsets —
without putting the offset on the air.  An observer without the key
sees slots happening on the configured period but cannot predict their
phase from one rotation window to the next.

By default the 32-byte key lives in module RAM only — a powered-down
seized device contains no coalition material on flash.  An operator
who explicitly accepts that trade-off can opt into key persistence by
setting `FSK_FLAG_PERSIST_KEY` (bit 0) in the optional `flags` byte.
The persist bit is sticky across `SET_COALITION` calls: clearing it on
a subsequent call also overwrites any previously-persisted key bytes
on flash with zeros, so opting back out is a real undo, not a marker.
The key is never echoed back via `GET_COALITION` regardless of where
it lives.  An all-zero key disables keyed-offset derivation even if
`enabled = 1` (the static offset is used instead, and the `key_loaded`
status bit reports 0).

**Payload** (36 or 37 bytes):
```
byte[0]      = 0x09
byte[1]      = enabled (1 / 0)
bytes[2..3]  = rotation_window_secs (u16 LE; minimum 60)
bytes[4..35] = 32-byte coalition key
byte[36]     = flags (optional; bit 0 = FSK_FLAG_PERSIST_KEY)
```

Legacy 36-byte payloads are accepted as `flags = 0` (no key persistence).

**Reply** (2 bytes): `[0x09, ok]`

#### `0x0A` GET_COALITION
Query coalition state.  The key is **never** echoed back.

**Reply** (7 bytes):
```
byte[0]      = 0x0A
byte[1]      = enabled (1 / 0)
bytes[2..3]  = rotation_window_secs (u16 LE)
byte[4]      = key_status bitmap:
                bit 0 = key_loaded   (a non-zero key is in RAM)
                bit 1 = key_persisted (key bytes are also on flash;
                                       a powered-down device retains them)
               Old clients that treat byte[4] as a boolean
               ("any nonzero ⇒ key is set") still see the right answer.
bytes[5..6]  = current_effective_offset_secs (u16 LE; the offset that
                will be used for the next slot evaluation, taking
                coalition mode into account)
```

### Scheduled rendezvous notes

- **Time-sync dependency.** Without `RTCQualityFromNet` (mesh time set,
  typically via NodeInfo from peers, GPS, or NTP), the schedule cannot
  fire.  `runOnce()` polls every 1 s waiting for valid time; once set,
  it begins firing slots normally.  A node that has just rebooted will
  miss slots until time syncs from peers.
- **Slot granularity.** Mesh time sync is second-precision at best
  (often ±1–2 s in practice).  Recommend `slot_duration_ms ≥ 2000` to
  absorb drift between peers.  `slot_duration_ms < 1000` is allowed
  but only really useful when nodes share a precise time source (GPS).
- **Coalition-secret offset (optional).**  By default,
  `phase_offset_secs` is plaintext.  Issue `SET_COALITION` (0x09)
  with a 32-byte preshared key to switch to the keyed-PRF derivation
  documented above; an observer without the key cannot predict slot
  phase. Both ends must hold the same key and have synced wall-clock
  time. The `rotation_window_secs` field controls how often the
  offset shifts (minimum 60 s).  No forward secrecy: a captured
  device leaks the key and predictability resumes.
- **Default off.** `enabled = 0` after every boot.  Hosts that want
  autonomous schedules must re-issue SET_SCHEDULE on connect.
- **Mode-exclusivity still holds.** During a slot the radio is OFF
  the LoRa mesh.  Pick `slot_duration_ms` smaller than your acceptable
  per-period mesh outage.

### Persistence

The radio params from `CONFIGURE` (0x01), the schedule from `SET_SCHEDULE`
(0x05), and the coalition non-key fields from `SET_COALITION` (0x09) all
round-trip through flash and survive reboot — ESP32 via `Preferences`
key `fskState`, NRF52 via `/prefs/fsk.dat` (binary, magic `FSKS`, ver 1).
Saves fire on each successful mutator; loads happen in the constructor.

The 32-byte coalition **key** persists only when the operator sets
`FSK_FLAG_PERSIST_KEY` in the `SET_COALITION` flags byte.  By default
the key remains RAM-only and must be re-supplied after every reboot —
matching the deniability posture for a powered-down seized device.
Clearing the persist bit on a subsequent `SET_COALITION` overwrites
any previously-stored key bytes on flash with zeros, so opting out
is a real undo.

The `CLEAR_QUEUE` and `ENQUEUE_TX` operations do **not** save state —
the TX queue is intentionally RAM-only and short-lived.  Frames pending
at reboot are lost.

### Threading & re-entrancy

Commands are processed on the main loop synchronously.  SEND and LISTEN both
hold the radio for their whole duration; back-to-back commands serialise
naturally.  The module rejects a SEND or LISTEN issued while another FSK
operation is in flight (this can only happen if the module is reentered from
unusual paths) with an internal error code.

### Interactions

- **Does not affect the LoRa TX queue.**  Pending LoRa packets stay queued
  during an FSK op and resume after `fskEnd()` restores the radio.
- **Does not interact with PrivacyMode rotation.**  FSK frame contents are
  whatever the host sends; identity rotation is irrelevant at the FSK layer.
- **Cap bit:** `CAP_BIT_FSK_SIDE_CHANNEL` (bit 13) is set on every build —
  the feature is symmetric across both supported radio chip families.

---

## Port 363 — Radio Diagnostics (`RadioDiagnosticsModule`)

Surfaces the radio chip's latched device-error bitmap (calibration
failures, PLL lock failures, XOSC start failures, image-rejection failures,
etc.).  Local-only: replies go via `sendToPhone`, never on the air.

Both SX126x and LR11x0 expose the same conceptual feature with different
opcodes and different bit layouts.  This module abstracts the per-chip
SPI commands behind virtuals on `RadioInterface` and returns a
`chip_family` byte alongside the bitmap so the host can decode correctly.

A non-zero bitmap is informational, not fatal — the chip latches
cumulative errors since the last clear.  Read periodically and clear to
detect new failures.

### Commands

#### `0x01` GET_ERRORS
Read the current latched error bitmap.

**Payload:** `[0x01]`

**Reply** (4 bytes, sent to phone):
```
byte[0]      = 0x01
byte[1]      = chip_family   (0 = unknown, 1 = SX126x, 2 = LR11x0)
bytes[2..3]  = errors (u16 LE; chip-specific layout — see tables below)
```

#### `0x02` CLEAR_ERRORS
Clear the latched error bitmap.  After clearing, a subsequent GET_ERRORS
reflects only failures that have happened since this point.

**Payload:** `[0x02]`

**Reply** (2 bytes):
```
byte[0] = 0x02
byte[1] = ok (1 = cleared, 0 = unsupported / SPI failure)
```

### SX126x bit layout (chip_family = 1)

| Bit | Meaning                            |
|----:|------------------------------------|
|   0 | RC64K calibration error            |
|   1 | RC13M calibration error            |
|   2 | PLL calibration error              |
|   3 | ADC calibration error              |
|   4 | Image-rejection calibration error  |
|   5 | XOSC start error                   |
|   6 | PLL lock error                     |
|   8 | PA ramp error                      |

Source: Semtech `DS_SX1261-2` datasheet §13.5.4 (`GetDeviceErrors`).

### LR11x0 bit layout (chip_family = 2)

| Bit | Meaning                            |
|----:|------------------------------------|
|   0 | LF RC calibration error            |
|   1 | HF RC calibration error            |
|   2 | ADC calibration error              |
|   3 | PLL calibration error              |
|   4 | Image-rejection calibration error  |
|   5 | HF XOSC start error                |
|   6 | LF XOSC start error                |
|   7 | PLL lock error                     |

Source: Semtech `UM_LR1110_W_APP` user manual §6.4.6 (`GetErrors`).

### Implementation notes

- RadioLib's `getDeviceErrors` (SX126x) and `getErrors` (LR11x0) are both
  `protected`, so this module reaches the chip via raw `SPIreadStream` /
  `SPIwriteStream` calls on the underlying `Module` instance — same
  pattern as `LR11x0Interface`'s chipEUI fetch.
- The bitmap is **latched** by the chip: errors stay set until cleared.
  Don't read it once and conclude "the radio is broken" — many of the
  calibration-error bits are normal at boot before calibration runs.
  Establish a baseline, clear, then read again after operating to
  surface new failures.
- This module is shipped unconditionally — no capability bit is needed.

### A3 — windowed jamming / channel-utilisation detector

Compiled in by default (`HAS_RADIO_DIAG_WINDOWED`) and shipped
unconditionally on this fork — no capability bit.  The module owns a 1 Hz
OSThread that reads the free-running `rxBad` and `rxGood` counters off
`RadioLibInterface`.  Over a configurable window it computes:

* **cad_busy_pct** — `rxBad / (rxBad + rxGood)` over the window, as a
  percentage.  Reusing the `cad_busy_pct` wire-format slot for the
  errored-receive ratio because both signals carry the same "channel
  looks hostile" semantics.  An earlier draft probed CAD via
  `isChannelActive()` directly, but that puts SX126x into standby for
  the duration of the probe (~64 ms at SF12/125 kHz) and at 1 Hz that
  costs real packets.  The free-running counters need no probing.
* **rx_err_per_min** — bad-receive delta scaled to per minute.

When either exceeds an operator threshold a `PUSH_ALERT` is emitted
toward the phone.  Thresholds are
transient (no NVS) — the host (`runtime/jamming.py` in meshbot) re-arms
on reconnect.

#### `0x03` SET_THRESHOLDS

**Payload** (6 bytes):
```
byte[0]      = 0x03
bytes[1..2]  = win_secs (u16 LE)        clamped to [5..600]
byte [3]     = reserved                 (was rssi_floor_thresh in plan; ignored)
byte [4]     = cad_busy_pct_thresh (u8) 0 = disable this metric
byte [5]     = rx_err_per_min_thresh (u8) 0 = disable this metric
```

**Reply** (2 bytes):
```
byte[0] = 0x03
byte[1] = ok (1 = applied, 0 = malformed)
```

#### `0x04` PUSH_ALERT *(auto-emitted)*

Sent toward the phone when a window closes with at least one threshold
exceeded.  Debounced to once per
`RADIODIAG_ALERT_DEBOUNCE_MS` (30 s) per kind so a sustained jam does
not flood the host link.

```
byte[0]      = 0x04
byte[1]      = alert_kind (1=jam, 2=CU, 3=combined)
byte[2]      = peak_rssi (i8) — placeholder, currently 0
byte[3]      = cad_busy_pct (u8)
byte[4]      = rx_err_per_min (u8)
bytes[5..6]  = window_secs (u16 LE)
```

#### `0x05` GET_METRICS

**Reply** (7 bytes):
```
byte[0]      = 0x05
bytes[1..2]  = window_secs (u16 LE)
byte [3]     = last_cad_busy_pct (u8)
byte [4]     = last_rx_err_per_min (u8)
byte [5]     = cad_busy_pct_thresh (u8)
byte [6]     = rx_err_per_min_thresh (u8)
```

---

## Port 364 — Priority TX (`PriorityTxModule`)

Aggressive non-cooperative TX path for "I want my message OUT, I don't
care if I clobber the channel."  Bypasses CAD/CSMA, the LoRa TX queue,
and the RebroadcastJitter delay.  Optionally lengthens preamble and
overrides TX power for the duration of the burst.  Repeats the packet
back-to-back with optional inter-repeat jitter.

The packet bytes are pre-encrypted by the host (same convention as
`RawSendModule` on port 352) — this module does not run the Router
encryption path.  Bytes 8..23 are the 16-byte on-air header, bytes
24..N are the encrypted body.  No knob downshifts modulation; that
would render the transmission undecodable by standard receivers on
the configured preset.

### Footgun limits (intentional)

- **Blackout takes precedence.**  If `BlackoutModule` (port 360) has a
  TX-mute active, BLAST is refused.  Blackout is the user's explicit
  "shut up now" surface and priority TX must not punch through it.
- **`config.lora.tx_enabled = false` is honoured.**  Refused.
- **Refuses if a LoRa TX is already in flight** (`sendingPacket != NULL`).
  Caller can retry once the queue drains.

### Compatibility

- **Modulation unchanged** — same SF / BW / CR / sync word as the
  configured preset, so the burst is decodable by any standard
  receiver on the channel.
- **Longer preamble is safe** — receivers sync on any contiguous ≥8
  preamble symbols.  Going from 16 → 64 only makes detection more
  reliable on duty-cycled receivers (which Meshtastic uses by default).
  Costs airtime: a 64-symbol preamble at SF9/125 kHz adds ~200 ms
  per frame.

### Commands

#### `0x01` BLAST
Send a single pre-built frame `repeats` times back-to-back, with the
specified preamble length and TX power.

**Payload** (24 + body bytes):
```
byte[0]      = 0x01
byte[1]      = repeats         (1..255; 0 → treated as 1)
bytes[2..3]  = repeat_jitter_ms (u16 LE; 0 = back-to-back, else random
                                 delay in [0, jitter] ms between repeats)
bytes[4..5]  = preamble_symbols (u16 LE; 0 = use the configured value)
byte[6]      = power_dbm        (int8 dBm; 0x7F = use the configured value;
                                 chip clamps to physical limits and may
                                 reject out-of-range, in which case the
                                 burst proceeds at the existing power)
byte[7]      = flags            (bit0 respect_cad, bit1 auto_preamble_max,
                                 bits 2..7 reserved — send 0)
bytes[8..23] = 16-byte on-air header (same layout as RawSendModule)
bytes[24..N] = encrypted body   (0..213 bytes)
```

**Reply** (9 bytes, sent to phone):
```
byte[0]      = 0x01
byte[1]      = ok               (1 = at least one frame transmitted, 0 = refused)
byte[2]      = err_code         (0 success; 1 short; 2 body; 3 from=0; 4 no radio;
                                 5 pool; 6 transmit failed; 7 channel busy at
                                 pre-flight CAD when respect_cad was set)
byte[3]      = frames_sent      (0..repeats)
bytes[4..7]  = airtime_ms       (u32 LE; total wall-clock for the burst)
byte[8]      = repeats_requested (echoes the request for sanity)
```

### Flag semantics

**`respect_cad` (bit 0)**.  Pre-flight CAD probe before the first TX.
If the channel is detected as busy, the BLAST is refused and `err_code = 7`
is returned.  CAD only runs once at the start; once the burst begins, the
configured `repeats` are emitted back-to-back regardless of channel state.
Without this bit (default), CAD is bypassed entirely.

**`auto_preamble_max` (bit 1)**.  Replace the explicit
`preamble_symbols` field with a runtime-computed value that covers the
airtime of a max-length LoRa packet (`MAX_LORA_PAYLOAD_LEN`) at the
current modem preset.  Useful for asserting channel ownership: any
in-flight packet on the air completes during your preamble, and other
nodes' CAD sees the channel as busy throughout the preamble.  The
firmware logs the chosen value at INFO.

Approximate auto-preamble values per common preset:

| Preset (SF / BW / CR) | Max packet airtime | Auto preamble |
|---|---:|---:|
| ShortFast (SF7 / 250 kHz / 4/5) | ~110 ms | ~54 symbols |
| MediumFast (SF9 / 250 kHz / 4/5) | ~390 ms | ~190 symbols |
| LongFast (SF11 / 250 kHz / 4/5) | **~2.0 s** | **~244 symbols** |
| LongModerate (SF11 / 125 kHz / 4/8) | ~5.5 s | ~672 symbols |
| VeryLongSlow (SF12 / 125 kHz) | ~9 s | ~1099 symbols |

Auto-preamble burns airtime — at LongFast the TX holds the carrier for
~2 seconds before the actual payload begins.  Combined with `repeats`,
a BLAST can monopolise the channel for tens of seconds.  Use
deliberately.

### Cap bit

`CAP_BIT_PRIORITY_TX` (bit 15).  Always set on this fork.

---

## Port 365 — RF-fingerprinting countermeasures (`RfFingerprintCountermeasuresModule`) — `HAS_RFFI_COUNTERMEASURES` only

Per-packet PHY-layer dither at the SX126x TX gate.  Three independently-toggleable
modes raise the variance of the controllable LoRa parameters so a deep-learning
RFFI classifier (see MDPI Sensors 2024) has a harder time fitting the chip's
hardware-intrinsic fingerprint:

* **TX-power dither** (mask bit 0) — uniform random offset within
  ±(`pwr_neg_q4`, `pwr_pos_q4`) dB clamped DOWN against the operator's
  configured power.  Defaults to ±1.5 dB.  Never raises above the
  configured power, so regulatory headroom is the operator's
  responsibility (acknowledged via the REGULATORY_ACK opcode below).
* **Preamble-length jitter** (mask bit 1) — random additional symbols
  in [0, `preamble_jitter`].  Within the LoRa ≥6 receiver-sync floor.
  Default 4 extra symbols.
* **CF micro-offset** (mask bit 2) — random hertz delta within
  ±`cf_max_hz`.  Default 200 Hz; safe for SF7+.

Restored on the next `startReceive()` so RX stays on the operator's
configured channel.  Cooperator: `PriorityTxModule` (port 364) — when
a BLAST is in flight, RFFI dither stands down for that packet so two
stacked TX overrides don't fight.

State persisted in NVS namespace `"rffi"` (ESP32 `Preferences`) /
`/prefs/rffi.dat` (NRF52).  Defaults: all dithers off, regulatory_ack
absent.  Build flag default OFF — operators must explicitly enable
`HAS_RFFI_COUNTERMEASURES` in `configuration.h`.

### Commands

#### `0x01` ENABLE
**Payload:** `[0x01, dither_mask u8]`

Refused with `ok=0` if `regulatory_ack` is not set.

**Reply** (2 bytes): `[0x01, ok]`

#### `0x02` DISABLE
**Payload:** `[0x02]`

**Reply** (2 bytes): `[0x02, 1]`

#### `0x03` SET_PARAMS
**Payload** (6 bytes): `[0x03, pwr_neg_q4 u8, pwr_pos_q4 u8,
preamble_jitter u8, cf_max_hz u16 LE]`

Q4 dB encoding: 1 LSB = 0.0625 dB.  E.g. 1.5 dB = 24.

**Reply** (2 bytes): `[0x03, ok]`

#### `0x04` STATUS
**Reply** (8 bytes):
```
byte[0]      = 0x04
byte[1]      = effective_dither_mask (0 when not enabled regardless of stored mask)
byte[2]      = pwr_neg_q4
byte[3]      = pwr_pos_q4
byte[4]      = preamble_jitter
bytes[5..6]  = cf_max_hz (u16 LE)
byte[7]      = regulatory_ack (1 if previously acknowledged, else 0)
```

#### `0x05` REGULATORY_ACK
**Payload** (3 bytes): `[0x05, 0xCE, 0x52]`

Operator acknowledges that the configured TX power leaves at least
`pwr_neg_q4 + pwr_pos_q4` Q4-dB headroom under the regional max so
the dither cannot push above legal limits.  Persisted; does not
need to be repeated across reboots.

**Reply** (2 bytes): `[0x05, ok]`

### Build flag

`HAS_RFFI_COUNTERMEASURES` is on by default for builds that ship this
fork — the dither TX gate is compiled in unconditionally and the
module is shipped without a capability bit.  Runtime activation still
requires the operator to send `REGULATORY_ACK` followed by `ENABLE`
with a non-zero dither mask.

### Notes

* Implementation lives in `SX126xInterface::configHardwareForSend` and
  `SX126xInterface::startReceive`.  Mid-burst PriorityTx (port 364)
  bursts set `RadioLibInterface::priorityTxOverridesActive`; the dither
  consults that flag and stands down so it doesn't clobber the burst's
  explicit preamble/power overrides.  LR11x0 has not been wired yet —
  add a parallel hook in `LR11x0Interface` when ready.
* The dither application uses Arduino's `random()` PRNG.  This is
  fine for fingerprinting countermeasures (we want statistical
  variance, not cryptographic unpredictability) but operators using
  the SX126x family's hardware RNG (`randomBytes`) for their own
  needs should be aware that RFFI's `random()` calls may shift the
  PRNG state.

---

## Port 366 — Originator TX Jitter (`OriginatorTxJitterModule`)

Holds packets *we originate* for a uniform random pre-TX delay so an observer cannot
correlate a local user action (button press, message send, scheduled telemetry tick) with
the over-the-air emission.  Sibling to `RebroadcastJitterModule` (354), which applies the
same defense to relayed packets.

When enabled with `jitter_ms > 0`, every packet for which `isFromUs(p)` is true is queued
in a small RAM-only ring (max 8 entries) for a uniform random delay in
`[0, jitter_ms]` ms.  Pre-flight work inside `Router::sendLocal` — local-loopback
delivery to apps on this node, channel resolution, hop-limit defaulting — happens
immediately on the original call; only the dispatch into `Router::send()` is held back.

If the queue is full when a new originated packet arrives, that packet is sent
immediately with no jitter applied.  The privacy property degrades gracefully under
load rather than dropping the user's traffic.

The defer queue is RAM-only and does not survive reboot — packets in flight at reboot
are lost, which is the same outcome upstream Meshtastic produces for any in-flight TX.

Default: `jitter_ms = 100` (uniform `[0, +100]` ms).

### Commands

#### `0x01` ENABLE / `0x02` DISABLE
Toggle the module.  No reply.

#### `0x03` SET_PARAMS
**Payload** (2 bytes):
```
byte[0] = 0x03
byte[1] = jitter_ms (0-255)
```
`jitter_ms == 0` keeps the module enabled but applies no deferral — useful for live
A/B comparison without losing the enable bit.  No reply.

#### `0x04` STATUS
**Reply** (2 bytes, sent to phone):
```
byte[0] = enabled: 1 or disabled: 0
byte[1] = jitter_ms (0-255)
```

### Notes

* The hook lives at the very end of `Router::sendLocal`, right before `send(p)`.  It
  catches every originator path that goes over the radio — text, telemetry, position,
  NodeInfo broadcasts, raw-frame injection from `RawSendModule`, etc.  Cover traffic
  (port 355) and Priority TX (port 364) take their own dispatch routes that bypass
  `sendLocal` and are intentionally **not** subject to originator jitter — both have
  their own timing semantics that this defense would clobber.
* The drain re-injects deferred packets via `router->send(p)` directly, skipping the
  re-entry of `sendLocal` (its pre-flight already happened on the original call).
* The Arduino `random()` PRNG provides the per-packet delay sample.  Statistical
  variance is what matters for the threat model; cryptographic unpredictability is
  not required.

---

## Port 367 — Panic Button (`PanicButtonModule`)

Operator-deliberate "burn current identity, cease all transmissions" primitive,
selectable from the device itself without a companion app.  Intended for
screen-and-button devices (T-Beam, Heltec V3/V4, T1000-E ESP32) where the
button is the only available input surface when the operator is acting under
pressure.

Trigger surfaces (any of):

* A **7-click** of the user button — wired in `ButtonThread.cpp` under
  `#if defined(ARCH_ESP32) && HAS_SCREEN`.  Adjacent to the existing 5-click
  PrivacyMode toggle, but distinct enough that an accidental count won't fire
  the wrong primitive.
* A wire-protocol `PANIC_CMD_ARM` packet on portnum 367 (companion app, CLI,
  or remote control).

### State machine

| State | Meaning |
|-------|---------|
| `IDLE`   | Nothing in progress. |
| `PENDING`| 3-second abort window after the trigger.  Any input event (button press, keyboard) cancels and returns to IDLE.  After the window elapses, commit fires. |
| `ENGAGED`| Commit done.  Privacy identity rotated (live, no reboot), and BlackoutModule has been put into sticky-on so the device is RF-silent and stays silent across reboots. |

The IDLE↔ENGAGED transition is persisted (ESP32 `Preferences` key `panicEng`,
NRF52 `/prefs/panic.dat`).  A device reboots into ENGAGED if it was committed
before the reset; companion software can then issue `PANIC_CMD_DISARM` to
lift the blackout when conditions allow.  PENDING is RAM-only — a reboot
during the abort window cancels.

The rotated identity is **never** restored on disarm.  Once a panic rotation
commits, the previous identity has no path back; that's the point.

### Commands

#### `0x01` ARM
Programmatic equivalent of the 7-click gesture.  Begins a 3-second PENDING
countdown, abortable by any subsequent input event (or an explicit `ABORT`).

**Payload** (1 byte): `[0x01]`.  No reply.

#### `0x02` ABORT
Cancel an in-flight PENDING countdown.  No-op when not currently PENDING.

**Payload** (1 byte): `[0x02]`.  No reply.

#### `0x03` DISARM
Exit the post-commit ENGAGED state: clear the sticky blackout flag so the
device transmits again and a reboot comes up unmuted.  No-op when not
currently ENGAGED.  The rotated privacy identity is **not** undone.

**Payload** (1 byte): `[0x03]`.  No reply.

#### `0x04` STATUS
Query module state.

**Reply** (4 bytes, sent to phone):
```
byte[0] = 0x04
byte[1] = state (0=IDLE, 1=PENDING, 2=ENGAGED)
byte[2] = pending_seconds_remaining (0 unless state == PENDING; rounded up)
byte[3] = blackout_sticky (mirror of BlackoutModule::isSticky() — useful for
          clients that want to confirm the post-commit RF gate is set)
```

### On-screen feedback (HAS_SCREEN builds)

The module uses `screen->showSimpleBanner()` to surface state transitions:

* `PANIC ARMED / Press to abort` — for the duration of the PENDING window.
* `Panic aborted` — after an abort.
* `PANIC ENGAGED` — after commit.
* `Panic disarmed` — after a wire DISARM.

### Notes

* The 7-click hook lives under `#if defined(ARCH_ESP32) && HAS_SCREEN` to
  match the existing 5-click PrivacyMode toggle's platform scope.  NRF52
  wiring is straightforward when the upstream `BUTTON_EVENT_MULTI_PRESSED`
  multi-click detection covers that platform.
* The wire opcodes (ARM / ABORT / DISARM / STATUS) work on every build that
  includes the module, regardless of MCU or screen presence — operators
  with a phone-bound interface aren't limited by the gesture's scope.
* `BlackoutModule::setStickyState(bool)` was added as a public API for
  cooperator modules; PanicButtonModule is its first caller.

---

## Port 359 — WireGuard Client Control (`WireGuardControlModule`) — ESP32-S3 only

Controls an on-device WireGuard client that runs as a lwIP netif on top of WiFi.
Compiled in only when the build defines `HAS_WIREGUARD` (currently `tbeam-s3-core`
and `heltec-v4`).  Intended to let a roaming node join an untrusted WiFi and
appear inside the user's home VPN with no gateway device.

When the persisted `default_route` flag is set, the tunnel becomes the default
route after handshake, so outbound MQTT, NTP, syslog, and admin dial-outs egress
via WG.  The previous default route is restored on tunnel teardown.

Config is persisted in ESP32 `Preferences` namespace `"wg"`: binary blob under
key `"cfg"`, single-byte enable flag under key `"en"`.

All commands are sent to portnum **359** addressed to the local node.

### Config blob

A packed 176-byte struct written by `SET_CONFIG` and persisted verbatim.
Raw 32-byte keys on the wire (not base64); the firmware base64-encodes them
when feeding `esp_wireguard`.

```
Off Sz  Field
 0  1   version                        (0x01)
 1  1   flags  (bit0=default_route, bit1=psk_present)
 2 32   private_key                    (32 bytes, raw)
34 32   peer_public_key                (32 bytes, raw)
66 32   preshared_key                  (32 bytes, raw; zero when !psk_present)
98 64   peer_endpoint_host             (null-terminated, DNS or IP literal)
162 2   peer_endpoint_port             (u16, little-endian)
164 4   address_v4                     (our tunnel IP)
168 1   address_prefix                 (e.g. 32)
169 4   allowed_ips_v4                 (single CIDR for v1)
173 1   allowed_ips_prefix             (0 ⇒ 0.0.0.0/0)
174 2   persistent_keepalive_secs      (u16, little-endian; 0 = disabled)
```

### Status blob

Returned by `ENABLE`, `DISABLE`, `STATUS`, `SET_CONFIG`, `CLEAR_CONFIG`.
19 bytes:

```
Off Sz  Field
 0  1   version                        (0x01)
 1  1   enabled                        (1 or 0)
 2  1   handshake_ok                   (1 or 0)
 3  4   last_handshake_seconds_ago     (u32, little-endian; 0xFFFFFFFF = never)
 7  4   tx_bytes                       (u32, little-endian; reserved, always 0 in v1)
11  4   rx_bytes                       (u32, little-endian; reserved, always 0 in v1)
15  4   tunnel_ip_v4                   (4 bytes; 0.0.0.0 if not up)
```

### Commands

#### `0x01` ENABLE
Set persistent enable flag to true and bring the tunnel up now if WiFi has
an IP.  Reply: status blob.

#### `0x02` DISABLE
Tear down the tunnel and persist enabled=false.  Reply: status blob.

#### `0x03` STATUS
Query current state.  Reply: status blob.

#### `0x04` SET_CONFIG
Persist a new config blob and (if enabled) re-bring up the tunnel.

**Payload:** `[0x04, <176-byte config blob>]` — total 177 bytes.

Reply: status blob.

#### `0x05` GET_CONFIG
Return a copy of the persisted config with `private_key`, `preshared_key`,
and `peer_endpoint_host` fields zeroed.  Useful for verifying non-secret
settings without exfiltrating keys or the home VPN endpoint hostname.

**Reply:** `[0x05, <176-byte redacted config blob>]` — total 177 bytes.
If no config has been persisted, the reply is sent with the blob's
`version` byte set to `0x00` (and all other fields zero).

#### `0x06` CLEAR_CONFIG
Wipe the persisted config blob and enable flag.  Tears down the tunnel if up.
Reply: status blob (all fields zero).

---

## Port 368 — Dualboot Net-OTA Control (`DualbootControlModule`) — ESP32 dualboot only

Operator command surface for triggering the dualboot selector's net-OTA listen
window from a host-side Meshtastic client.  Compiled in only when the build
defines both `MDB_DUALBOOT` and `MDB_NET_OTA_HEADLESS` (currently the
`heltec-v4-dualboot` and `tbeam-s3-core-dualboot` envs).

The two commands wrap helpers in `src/platform/esp32/MeshDualbootHook.h`:

- `SET_WIFI` writes the STA creds to the shared `nvs_sel` partition (keys
  `nf_ssid`, `nf_psk` in namespace `mdb`).  Does not reboot.  Useful to
  pre-stage creds without yielding the device.
- `REQUEST_NET_FLASH` writes creds + `nf_timeout_s` + `nf_pending=1`,
  switches `otadata` to point at the factory partition, and reboots into
  the selector.  After the reboot the selector reads `nf_pending`, brings
  WiFi up, and listens for `timeout_s` seconds for an authenticated push
  on TCP/5050.  Selector-side details, including the listen-loop and
  signed-bin verification, live in the `mesh-dualboot` repo (`mdb_net_ota.cpp`).

All commands are sent to portnum **368** addressed to the local node.

### Transport restriction (security)

Both commands are accepted **only when the packet was injected locally**
— USB serial, BLE, or the TCP phone-API. Packets arriving over the LoRa
mesh or via an MQTT bridge are rejected with `FORBIDDEN_VIA_MESH`.

Why: the bin-level HMAC verifier on the selector side uses the same PSK
the requester named in `REQUEST_NET_FLASH`. If a mesh-side attacker
could trigger this, they would also control the HMAC key — the
selector would happily accept their signed payload and write it to an
OTA slot, giving the attacker arbitrary code execution on the victim's
next selector boot. (Build-time Ed25519 verification mode is unaffected
by this attack, but most deployments run HMAC-only.)

The check is defended by the `(rx_snr == 0 && rx_rssi == 0 && !via_mqtt)`
triple: the radio chip's noise-floor offset guarantees a real LoRa
receive never produces `(0, 0)` (see `RadioLibInterface.cpp`), so an
attacker can't spoof local-injection over the air.

`SET_WIFI` is gated identically to `REQUEST_NET_FLASH` so the two-step
"prime the creds today, mesh-trigger the reboot tomorrow" attack is
also blocked.

### Wire format

Length-prefixed strings: 1-byte `len` followed by `len` bytes of UTF-8.
SSID limit is 32 bytes (802.11), PSK limit is 64 bytes (WPA2 passphrase
is 8–63 ASCII; WPA2-PSK hex is 64 ASCII chars).  An empty SSID is
rejected as `BAD_REQUEST`.

### Status codes

| Code | Macro                                | Meaning                                                |
|----:|---------------------------------------|--------------------------------------------------------|
|   0 | `MDB_CTRL_STATUS_OK`                  | command applied                                        |
|   1 | `MDB_CTRL_STATUS_NVS_WRITE_FAILED`    | could not init / write `nvs_sel`                       |
|   2 | `MDB_CTRL_STATUS_BAD_REQUEST`         | malformed body, length-prefix overrun, or empty SSID   |
|   3 | `MDB_CTRL_STATUS_FORBIDDEN_VIA_MESH`  | command arrived over LoRa-mesh / MQTT, not local API   |

### Commands

#### `0x01` SET_WIFI
Persist STA creds in `nvs_sel` for the selector to consume on its next
listen-window bringup.  Does not reboot, does not set `nf_pending`.

**Payload:** `[0x01, ssid_len, ssid…, psk_len, psk…]`

**Reply:** `[0x81, status]` — 2 bytes.

#### `0x02` REQUEST_NET_FLASH
Persist STA creds, `nf_timeout_s` (clamped selector-side to a sane
default at 0 / >3600), and `nf_pending=1`, then reboot into the
selector.  This call does not return on success.

**Payload:** `[0x02, ssid_len, ssid…, psk_len, psk…, timeout_lo, timeout_hi]`

`timeout_s` is u16 little-endian.

**Reply:** none on success (device reboots).  On NVS-write failure,
`[0x82, MDB_CTRL_STATUS_NVS_WRITE_FAILED]`.  On a malformed body,
`[0x82, MDB_CTRL_STATUS_BAD_REQUEST]`.

---

## Build flag: `DEBUG_PHONE_LATENCY`

Off by default. When defined, the firmware emits `[phone-lat]` `LOG_DEBUG` lines
at four checkpoints on the phone-API reply path:

| Stage           | File / function                        | When it logs                                |
|-----------------|----------------------------------------|---------------------------------------------|
| `sendLocal`     | `Router::sendLocal()`                  | only on `RX_SRC_USER` (phone → firmware)    |
| `callModules`   | `MeshModule::callModules()`            | every received packet dispatched to modules |
| `sendToPhone`   | `MeshService::sendToPhone()`           | every reply enqueued for the phone          |
| `emitTxBuffer`  | `StreamAPI::emitTxBuffer()`            | every framed FromRadio frame written to UART|

Each line carries `portnum=...` and `t=<millis>`; diff the `t` values across a
slow round-trip to find which stage owns the variance. Enable with e.g.
`build_flags = -DDEBUG_PHONE_LATENCY` in the variant's `platformio.ini`.
