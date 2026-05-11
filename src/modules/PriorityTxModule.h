// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 The Official Mesh Admin

#pragma once

#include "PrivatePortnums.h"
#include "SinglePortModule.h"

/**
 * Command byte: blast a pre-built Meshtastic frame onto the LoRa air with
 * mesh-cooperative niceties disabled — bypasses CAD/CSMA backoff, the TX
 * queue, and the rebroadcast-jitter delay; optionally lengthens the
 * preamble and repeats the frame back-to-back. For "I want my message
 * through, I don't care if I clobber the channel."
 *
 * The packet bytes are pre-encrypted by the host (same convention as
 * RawSendModule on port 352) — this module does not run the Router
 * encryption path. Bytes 7..22 are the 16-byte on-air header, bytes 23..N
 * are the encrypted body.
 *
 * Honoured constraints (footgun limits):
 * - BlackoutModule (port 360) takes precedence; if a blackout is active
 *   the BLAST is refused. Blackout is the user's explicit "shut up now"
 *   surface and priority TX must not punch through it.
 * - `config.lora.tx_enabled = false` is honoured.
 * - If a normal LoRa TX is already in flight (`sendingPacket != NULL`)
 *   the BLAST is refused — caller can retry once the queue drains.
 *
 * Payload layout (24 + body bytes):
 *   byte[0]      = 0x01
 *   byte[1]      = repeats         (1..255; 0 → treated as 1)
 *   bytes[2..3]  = repeat_jitter_ms (u16 LE; 0 = back-to-back, else random
 *                                    delay in [0, jitter] between repeats)
 *   bytes[4..5]  = preamble_symbols (u16 LE; 0 = use the configured value)
 *   byte[6]      = power_dbm        (int8; 0x7F = use the configured value,
 *                                    else int8 dBm; chip clamps to physical
 *                                    limits and rejects out-of-range)
 *   byte[7]      = flags            (bit0 respect_cad, bit1 auto_preamble_max,
 *                                    bits 2..7 reserved)
 *   bytes[8..23] = 16-byte on-air header
 *                  (to:4, from:4, id:4, flags:1, channel:1, next_hop:1, relay:1
 *                   — same layout as RawSendModule)
 *   bytes[24..N] = encrypted body   (0..213 bytes)
 *
 * Reply (9 bytes, sent to phone):
 *   byte[0]      = 0x01
 *   byte[1]      = ok           (1 = at least one frame transmitted, 0 = refused / failed)
 *   byte[2]      = err_code     (0 on success, otherwise an internal err code)
 *   byte[3]      = frames_sent  (0..repeats)
 *   bytes[4..7]  = airtime_ms   (u32 LE; total wall-clock for the burst)
 *   byte[8]      = repeats_requested (echoed for sanity)
 */
#define PRIORITYTX_CMD_BLAST 0x01

#define PRIORITYTX_HEADER_LEN 16     // matches MESHTASTIC_HEADER_LENGTH
#define PRIORITYTX_OPTIONS_LEN 8     // 0x01 byte + repeats + jitter + preamble + power + flags
#define PRIORITYTX_BODY_MAX 213      // chosen so the full command fits in the 237-byte payload cap

/// Sentinel value for power_dbm meaning "use the radio's currently-configured power."
#define PRIORITYTX_POWER_USE_CONFIGURED 0x7F

/// Wire-format flags byte (position [7]) — bit positions match
/// `RadioLibInterface::PRIORITY_TX_FLAG_*`.
///
/// `respect_cad`: pre-flight CAD probe before the first TX.  If the channel
/// is detected as busy, the BLAST is refused (err_code = 7).  The default
/// (bit clear) bypasses CAD entirely — this is the original "go now"
/// behaviour.
///
/// `auto_preamble_max`: replace the explicit `preamble_symbols` field with a
/// runtime-computed value that covers the airtime of a max-length LoRa
/// packet at the current modem preset.  Useful for asserting channel
/// ownership: any in-flight packet completes before your payload begins,
/// and other nodes' CAD sees the channel as busy throughout your preamble.
/// Burns airtime — at LongFast (SF11/250 kHz) this is ~244 symbols (~2 s);
/// at LongModerate (SF11/125 kHz CR4/8) ~672 symbols (~5.5 s).
#define PRIORITYTX_FLAG_RESPECT_CAD       (1u << 0)
#define PRIORITYTX_FLAG_AUTO_PREAMBLE_MAX (1u << 1)

/**
 * PriorityTxModule — aggressive LoRa TX path that bypasses cooperative
 * CSMA/queue/jitter behaviours. Use when getting a specific message out
 * is more important than playing nicely with the mesh.
 *
 * Local-only: replies via `sendToPhone`, no airtime. Module rejects
 * mesh-originated requests (addressed-to-me check).
 *
 * Controlled via packets on portnum PORTNUM_PRIORITY_TX (364).
 */
class PriorityTxModule : public SinglePortModule
{
  public:
    PriorityTxModule();

    virtual ProcessMessage handleReceived(const meshtastic_MeshPacket &mp) override;

  private:
    void handleBlast(const meshtastic_MeshPacket &mp);
};

extern PriorityTxModule *priorityTxModule;
