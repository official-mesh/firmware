// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 The Official Mesh Admin

#pragma once

#include "configuration.h"
#include "MeshModule.h"
#include "SinglePortModule.h"
#include "concurrency/OSThread.h"

/**
 * RawRecvModule — passive frame observer.
 *
 * When enabled, every received MeshPacket (decoded or still-encrypted) is
 * copied into a phone-bound MeshPacket on PORTNUM_RAW_RECV (358) whose
 * decoded payload is a fixed-layout observation blob (see PRIVATE_PORTS.md).
 * The observation is delivered via service->sendToPhone() only — it is
 * never re-transmitted to the mesh and does not touch the node's message
 * store.
 *
 * State (on/off) is persisted across reboots alongside the other privacy-
 * adjacent prefs (NRF52: PrivacyStateBin.rawRecvEnabled; ESP32: Preferences
 * key "rawRecv" in namespace "meshtastic").
 *
 * Control is via a sibling module RawRecvControlModule on the same portnum:
 *   0x01 ENABLE  — persist enabled = true, no reply
 *   0x02 DISABLE — persist enabled = false, no reply
 *   0x04 STATUS  — reply (4 bytes): [enabled, format_version=RAW_RECV_OBS_VERSION, 0, 0]
 */

/// Observation payload format version byte emitted on port 358.
/// v0x01 was the 32-byte header; v0x02 extends it with RF metadata
/// (CFO, modem config, preamble length, noise floor) — see PRIVATE_PORTS.md.
#define RAW_RECV_OBS_VERSION 0x02

/// v2 observation header length (bytes before body).
#define RAW_RECV_OBS_HEADER_LEN 49

/// Legacy v1 header length — preserved so the control-port observation-echo
/// guard can recognise an echoed v1 observation (length ≥ 32, byte 0 = 0x01)
/// in addition to v2 ones, even though firmware no longer emits v1.
#define RAW_RECV_OBS_HEADER_LEN_V1 32
#define RAW_RECV_OBS_VERSION_V1    0x01

/// Observation flag bits (byte 1 of header).
#define RAW_RECV_OBS_FLAG_BODY_PLAINTEXT 0x01
#define RAW_RECV_OBS_FLAG_PKI_ENCRYPTED  0x02
#define RAW_RECV_OBS_FLAG_DECODE_OK      0x04

/// v2 ext_flags bitfield (header bytes 30..31, little-endian u16).
/// Set when the corresponding field in the v2 tail is valid; cleared when
/// the radio didn't surface it on this build / this packet.
#define RAW_RECV_OBS_EXT_CFO_VALID          0x0001
#define RAW_RECV_OBS_EXT_MODEM_CONFIG_VALID 0x0002
#define RAW_RECV_OBS_EXT_PREAMBLE_VALID     0x0004
#define RAW_RECV_OBS_EXT_NOISE_FLOOR_VALID  0x0008

/// Control byte values for port 358 command frames.
#define RAW_RECV_CMD_ENABLE  0x01
#define RAW_RECV_CMD_DISABLE 0x02
#define RAW_RECV_CMD_STATUS  0x04

/// B1 multi-SF scan opcodes (HAS_RAW_RECV_SCAN compile-flag gated; cap-hi bit 2).
#define RAW_RECV_CMD_SCAN        0x05
#define RAW_RECV_CMD_SCAN_STATUS 0x06
#define RAW_RECV_CMD_SCAN_ABORT  0x07

/// Multi-SF scan slot — one entry of the SCAN opcode payload table.
/// Wire layout (little-endian): cf_hz u32 || sf u8 || bw_khz u16 || dwell_ms u16.
struct __attribute__((packed)) RawRecvScanSlot {
    uint32_t cf_hz;
    uint8_t  sf;
    uint16_t bw_khz;
    uint16_t dwell_ms;
};
/// Cap on the slot table — keeps the SCAN payload inside a single Data
/// payload (max 240 bytes; 1 cmd + 1 count + 16×9 = 146 bytes well under).
#define RAW_RECV_SCAN_MAX_SLOTS 16

/// Runtime accessor — cached copy of the persisted enable flag.
/// Exposed so the control module can flip it atomically with persistence.
bool rawRecvIsEnabled();
void rawRecvSetEnabled(bool enabled);

class RawRecvModule : public MeshModule
{
  public:
    RawRecvModule();

  protected:
    virtual bool wantPacket(const meshtastic_MeshPacket *p) override;
    virtual ProcessMessage handleReceived(const meshtastic_MeshPacket &mp) override;
};

class RawRecvControlModule : public SinglePortModule
#if HAS_RAW_RECV_SCAN
                           , private concurrency::OSThread
#endif
{
  public:
    RawRecvControlModule();

  protected:
    virtual ProcessMessage handleReceived(const meshtastic_MeshPacket &mp) override;

#if HAS_RAW_RECV_SCAN
    /// OSThread tick — advances the multi-SF scan one slot at a time.
    /// Returns the dwell of the current slot in ms, or disable() when
    /// the scan completes / was aborted.
    virtual int32_t runOnce() override;

  private:
    /// In-memory slot table; small enough to live on the heap as a fixed array.
    RawRecvScanSlot _scanSlots[RAW_RECV_SCAN_MAX_SLOTS];
    uint8_t  _scanSlotCount  = 0;
    uint8_t  _scanCurrent    = 0;
    bool     _scanRunning    = false;
    /// True when the scan thread previously raised BlackoutModule's
    /// runtime mute and therefore owes a corresponding clear on exit.
    bool     _scanMutedBlackout = false;

    /// Send a SCAN_STATUS reply describing the current state.  Used by
    /// the SCAN_STATUS opcode and as an ack for SCAN / SCAN_ABORT.
    void sendScanStatusReply(NodeNum to);
    /// Stop the scan and restore the operator's normal channel.  Safe
    /// to call when not running (no-op in that case).
    void stopScan();
#endif
};

extern RawRecvModule *rawRecvModule;
extern RawRecvControlModule *rawRecvControlModule;
