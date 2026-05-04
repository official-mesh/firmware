// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 The Official Mesh Admin

#pragma once

#include "FskParams.h"
#include "PrivatePortnums.h"
#include "SinglePortModule.h"
#include "concurrency/OSThread.h"

/**
 * Command byte: load a new FSK configuration (radio stays in LoRa).
 *
 * Payload (33 bytes): `[0x01, FskParams (32 bytes packed, see FskParams.h)]`
 *
 * Reply (2 bytes, sent to phone):
 *   byte[0] = 0x01
 *   byte[1] = ok (1 = stored, 0 = invalid)
 */
#define FSK_CMD_CONFIGURE 0x01

/**
 * Command byte: send a single raw FSK frame.
 *
 * Payload (1 + len bytes): `[0x02, frame bytes...]`
 *
 * The module switches the radio out of LoRa and into FSK using the most
 * recently CONFIGUREd params (or built-in defaults if no CONFIGURE has
 * happened yet), transmits the frame, and switches back to LoRa.
 *
 * Reply (7 bytes, sent to phone):
 *   byte[0]      = 0x02
 *   byte[1]      = ok (1 / 0)
 *   byte[2]      = err_code (RadioLib error, cast to uint8)
 *   bytes[3..6]  = airtime_ms (u32 LE)
 */
#define FSK_CMD_SEND 0x02

/**
 * Command byte: open an FSK receive window.
 *
 * Payload (4 bytes):
 *   byte[0]      = 0x03
 *   bytes[1..2]  = timeout_ms (u16 LE)  — 0 means "1 ms" (effectively a probe)
 *   byte[3]      = max_frames  (u8)     — 0 means "no cap"
 *
 * The radio switches to FSK and listens. Each received frame is delivered
 * as its own port-362 packet to the host (see frame delivery layout
 * below). The window terminates when timeout expires, `max_frames` have
 * been delivered, or a hard error occurs. After the window closes, the
 * radio is restored to LoRa and a final `0x83` summary packet is emitted.
 *
 * Per-frame packet (3 + len bytes):
 *   byte[0]      = 0x03
 *   byte[1]      = rssi_dbm (int8)
 *   byte[2]      = frame_len (u8)
 *   bytes[3..N]  = frame bytes
 *
 * Window-done summary (4 bytes):
 *   byte[0]      = 0x83
 *   byte[1]      = err_code (0 = clean exit / timeout, else RadioLib err)
 *   bytes[2..3]  = frames_received (u16 LE)
 */
#define FSK_CMD_LISTEN 0x03
#define FSK_RX_FRAME_REPLY 0x03      // per-frame delivery uses the same opcode echo
#define FSK_RX_DONE_REPLY 0x83       // listen-window terminator

/**
 * Command byte: query module state.
 *
 * Reply (11 bytes):
 *   byte[0]       = 0x04
 *   byte[1]       = current_mode (0 = LoRa, 1 = FSK active)
 *   bytes[2..5]   = frames_rx since boot (u32 LE)
 *   bytes[6..9]   = frames_tx since boot (u32 LE)
 *   byte[10]      = configured (1 if CONFIGURE has run, 0 if defaults)
 */
#define FSK_CMD_STATUS 0x04

/**
 * Command byte: install or update the periodic FSK rendezvous schedule.
 *
 * When enabled, the module wakes on its own at every slot boundary,
 * switches the radio to FSK, drains pending TX (if any), receives for the
 * remainder of the slot (in BOTH/RX modes), and returns to LoRa. Slots are
 * defined against mesh wall-clock time (RTCQualityFromNet) — both ends of a
 * coalition use matching `period_secs / phase_offset_secs / slot_duration_ms`
 * to converge in FSK at the same moments without explicit coordination.
 *
 * Examples:
 *   - top + bottom of every hour, 5 s slots:
 *       period_secs=1800, slot_duration_ms=5000, phase_offset_secs=0
 *   - top of every hour only:
 *       period_secs=3600, slot_duration_ms=5000, phase_offset_secs=0
 *   - every minute, 1 s slots:
 *       period_secs=60, slot_duration_ms=1000, phase_offset_secs=0
 *
 * Payload (10 bytes):
 *   byte[0]      = 0x05
 *   bytes[1..2]  = period_secs (u16 LE; 0 = disable)
 *   bytes[3..4]  = slot_duration_ms (u16 LE; recommend ≥ 1000)
 *   bytes[5..6]  = phase_offset_secs (u16 LE; 0 ≤ offset < period)
 *   byte[7]      = mode (0=RX, 1=TX_IF_PENDING, 2=BOTH)
 *   byte[8]      = enabled (1/0)
 *
 * Reply (2 bytes): `[0x05, ok]`
 */
#define FSK_CMD_SET_SCHEDULE 0x05

/**
 * Command byte: query the current schedule and counters.
 *
 * Reply (11 bytes):
 *   byte[0]       = 0x06
 *   bytes[1..2]   = period_secs (u16 LE)
 *   bytes[3..4]   = slot_duration_ms (u16 LE)
 *   bytes[5..6]   = phase_offset_secs (u16 LE)
 *   byte[7]       = mode
 *   byte[8]       = enabled (1/0)
 *   byte[9]       = currently_in_slot (1/0)
 *   byte[10]      = tx_queue_depth (current count)
 */
#define FSK_CMD_GET_SCHEDULE 0x06

/**
 * Command byte: append a frame to the TX queue. The frame transmits at
 * the next eligible scheduled slot (if mode allows TX), in FIFO order.
 *
 * Payload (1 + len bytes): `[0x07, frame bytes...]`
 *
 * Reply (3 bytes):
 *   byte[0]       = 0x07
 *   byte[1]       = ok (1 = enqueued, 0 = full or empty)
 *   byte[2]       = queue_depth_after (0 .. FSK_TX_QUEUE_DEPTH)
 */
#define FSK_CMD_ENQUEUE_TX 0x07

/**
 * Command byte: drop all pending TX frames.
 *
 * Reply (2 bytes):
 *   byte[0]       = 0x08
 *   byte[1]       = previous_queue_depth (informational)
 */
#define FSK_CMD_CLEAR_QUEUE 0x08

/// Schedule mode bytes.
#define FSK_SCHED_MODE_RX 0
#define FSK_SCHED_MODE_TX_IF_PENDING 1
#define FSK_SCHED_MODE_BOTH 2

/**
 * Command byte: install / clear coalition-secret offset derivation.
 *
 * When enabled, the static `phase_offset_secs` in SET_SCHEDULE is replaced
 * at slot-check time by `SHA256(key || window) mod period_secs`, where
 * `window = floor(now_secs / rotation_window_secs)`. All coalition members
 * share the same 32-byte key out of band, see the same `now_secs` (mesh
 * time sync), and therefore compute identical offsets — without putting
 * the offset on the air. An observer without the key sees slots happen on
 * the configured period but cannot predict their phase.
 *
 * By default the 32-byte key lives in RAM only — a powered-down seized
 * device contains no coalition material on flash. The optional `flags`
 * byte (legacy 36-byte payloads = flags 0) lets an operator opt into
 * key persistence with `FSK_FLAG_PERSIST_KEY`. Persistence is sticky
 * across SET_COALITION calls: clearing the bit on a subsequent call
 * also overwrites any previously-persisted key bytes with zeros.
 *
 * The key is never echoed back via GET_COALITION. SET_COALITION with
 * `enabled = 0` and an all-zero key disables the feature and zeroes
 * the stored (and any persisted) key.
 *
 * Payload (36 or 37 bytes):
 *   byte[0]      = 0x09
 *   byte[1]      = enabled (1 / 0)
 *   bytes[2..3]  = rotation_window_secs (u16 LE; minimum 60)
 *   bytes[4..35] = 32-byte coalition key
 *   byte[36]     = flags (optional; bit 0 = FSK_FLAG_PERSIST_KEY)
 *
 * Reply (2 bytes): `[0x09, ok]`
 */
#define FSK_CMD_SET_COALITION 0x09

/// SET_COALITION flags byte (optional payload[36]).
#define FSK_FLAG_PERSIST_KEY (1u << 0)

/**
 * Command byte: query coalition state. The key is **never** echoed back.
 *
 * Reply (7 bytes):
 *   byte[0]      = 0x0A
 *   byte[1]      = enabled (1 / 0)
 *   bytes[2..3]  = rotation_window_secs (u16 LE)
 *   byte[4]      = key_status bitmap:
 *                    bit 0 = key_loaded   (a non-zero key is in RAM)
 *                    bit 1 = key_persisted (the key is also on flash;
 *                                            a powered-down device retains it)
 *                  Old clients that treat byte[4] as a boolean
 *                  ("any nonzero ⇒ key is set") still see the right answer.
 *   bytes[5..6]  = current_effective_offset_secs (u16 LE; the offset that
 *                  will be used for the next slot evaluation, taking
 *                  coalition mode into account)
 */
#define FSK_CMD_GET_COALITION 0x0A

/// GET_COALITION reply byte[4] bits.
#define FSK_COAL_STATUS_KEY_LOADED    (1u << 0)
#define FSK_COAL_STATUS_KEY_PERSISTED (1u << 1)

/// Minimum rotation window. Below this, time-sync drift across coalition
/// peers risks landing them on different offsets.
#define FSK_COALITION_MIN_WINDOW_SECS 60
#define FSK_COALITION_KEY_LEN 32

/// Maximum frames buffered for transmission at scheduled slots.
#define FSK_TX_QUEUE_DEPTH 4
#define FSK_TX_QUEUE_FRAME_MAX 240

/**
 * FskSideChannelModule — bidirectional GFSK side-channel between
 * cooperating peers, invisible to LoRa-only observers.
 *
 * Both SX1262 and LR1110 multi-modem radios are supported via the
 * `fskBegin / fskTransmit / fskReceive / fskEnd` virtuals on
 * RadioInterface. Cross-chip interop just works as long as both ends
 * agree on bitrate / deviation / RX bandwidth / sync word.
 *
 * Mode-exclusivity: while in FSK mode, the radio is OFF the LoRa mesh.
 * Calls to fskTransmit/fskReceive block the main loop for their
 * duration; design caller-side scheduling accordingly. The module
 * always restores LoRa receive before returning a reply to the phone.
 *
 * Local-only: replies go to the connected host via `sendToPhone`,
 * never broadcast on the mesh, and the module rejects any packet not
 * addressed to this node.
 *
 * Controlled via packets on portnum PORTNUM_FSK_SIDE_CHANNEL (362).
 */
struct FskSchedule {
    bool enabled = false;
    uint16_t period_secs = 0;
    uint16_t slot_duration_ms = 0;
    uint16_t phase_offset_secs = 0;
    uint8_t mode = FSK_SCHED_MODE_BOTH;
};

class FskSideChannelModule : public SinglePortModule, private concurrency::OSThread
{
  public:
    FskSideChannelModule();

    virtual ProcessMessage handleReceived(const meshtastic_MeshPacket &mp) override;

  protected:
    /// Periodic poller. When the schedule is enabled and mesh time is valid,
    /// fires the FSK rendezvous slot at each `(K * period + phase_offset)`
    /// epoch second.
    virtual int32_t runOnce() override;

  private:
    FskParams currentParams;
    bool configured = false;
    bool currentlyInFsk = false;
    uint32_t framesRx = 0;
    uint32_t framesTx = 0;

    FskSchedule schedule;
    uint32_t lastSlotEpochSecs = 0; // guards against re-entering the same slot

    bool coalitionEnabled = false;
    uint16_t coalitionRotationWindowSecs = 3600; // default 1 hour
    uint8_t coalitionKey[FSK_COALITION_KEY_LEN] = {0};
    bool coalitionKeySet = false;
    bool coalitionKeyPersisted = false; // when true, key is also on flash; default off

    struct PendingFrame {
        uint8_t len;
        uint8_t data[FSK_TX_QUEUE_FRAME_MAX];
    };
    PendingFrame txQueue[FSK_TX_QUEUE_DEPTH];
    uint8_t txQueueHead = 0;
    uint8_t txQueueCount = 0;

    void handleConfigure(const meshtastic_MeshPacket &mp);
    void handleSend(const meshtastic_MeshPacket &mp);
    void handleListen(const meshtastic_MeshPacket &mp);
    void handleStatus(const meshtastic_MeshPacket &mp);
    void handleSetSchedule(const meshtastic_MeshPacket &mp);
    void handleGetSchedule(const meshtastic_MeshPacket &mp);
    void handleEnqueueTx(const meshtastic_MeshPacket &mp);
    void handleClearQueue(const meshtastic_MeshPacket &mp);
    void handleSetCoalition(const meshtastic_MeshPacket &mp);
    void handleGetCoalition(const meshtastic_MeshPacket &mp);

    /// Effective slot offset for this evaluation. When coalition mode is
    /// enabled and a key is loaded, returns SHA256(key || window)[0..3]
    /// mod period_secs; otherwise returns schedule.phase_offset_secs.
    uint16_t computeEffectiveOffset(uint32_t now_secs) const;

    /// Allocate a reply packet pre-filled with portnum + request_id + to.
    meshtastic_MeshPacket *allocReply(const meshtastic_MeshPacket &mp);

    /// Enter FSK, drain TX (mode allowing) + listen (mode allowing) until
    /// the slot expires, exit FSK. Increments framesTx / framesRx and
    /// streams received frames to the host.
    void runScheduledSlot(const meshtastic_MeshPacket *originForReplyTo);
    void deliverFrameToHost(const uint8_t *data, size_t len, int16_t rssi, const meshtastic_MeshPacket *origin);

    bool enqueueTx(const uint8_t *data, size_t len);
    bool popTx(PendingFrame &out);

    /// Persistence — schedule + coalition non-key + radio params always
    /// round-trip through flash. The 32-byte coalition key is written to
    /// flash only when `coalitionKeyPersisted == true`; otherwise zeros
    /// are written into the key slot so a previously-persisted key is
    /// overwritten when the operator opts back out.
    void loadState();
    void saveState();
};

extern FskSideChannelModule *fskSideChannelModule;
