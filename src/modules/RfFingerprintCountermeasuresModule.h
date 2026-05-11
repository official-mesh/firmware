// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 The Official Mesh Admin

#pragma once

#include "PrivatePortnums.h"
#include "SinglePortModule.h"

/**
 * RfFingerprintCountermeasuresModule (port 365, C2)
 *
 * RF-fingerprinting (RFFI) deep-learning research can identify the
 * specific SX126x / LR1110 chip emitting a packet from PHY-layer
 * artefacts even when MAC-layer identity rotates.  This module
 * introduces three independently-toggleable per-packet dithers at the
 * RadioLibInterface TX gate so the controllable PHY parameters vary
 * from packet to packet, raising the variance the fingerprinter has
 * to fit:
 *
 *   * **TX-power dither**   — bit 0 of `dither_mask`.  Per-packet
 *     uniform random offset within ±(`pwr_neg_q4`, `pwr_pos_q4`) dB
 *     applied around the configured power.  Always clamped down to the
 *     legal regional max — never up.
 *   * **Preamble-length jitter** — bit 1.  Per-packet random preamble
 *     symbol count in `[base, base + preamble_jitter]`, base = 8.  Stays
 *     within the ≥6-symbol receiver-sync floor.
 *   * **CF micro-offset**   — bit 2.  Per-packet small carrier-frequency
 *     offset Δf ∈ ±`cf_max_hz`.  Default range stays well inside chip
 *     and regional tolerance for SF7+; off by default for SF5 / SF6.
 *
 * **Regulatory acknowledgement gate.**  ENABLE refuses unless the
 * operator has previously called REGULATORY_ACK with the magic bytes
 * `[0x05, 0xCE, 0x52]`, which sets a persistent NVS flag.  This is
 * defence-in-depth on top of the build-time `HAS_RFFI_COUNTERMEASURES`
 * gate (default OFF) and the runtime ENABLE/DISABLE.  Operators are
 * still responsible for verifying the configured TX power leaves
 * enough headroom under the regional max for the dither range.
 *
 * Cooperator: PriorityTxModule (port 364) takes precedence — when a
 * BLAST sets a per-packet TX-power override, the RFFI dither stands
 * down for that packet so two stacked overrides don't fight.
 */
class RfFingerprintCountermeasuresModule : public SinglePortModule
{
  public:
    RfFingerprintCountermeasuresModule();

    virtual ProcessMessage handleReceived(const meshtastic_MeshPacket &mp) override;

    /// Runtime accessors — read by the TX-gate hook in
    /// `RadioLibInterface::send` (or wherever the dither is wired in).
    bool isEnabled() const { return _enabled && _regulatoryAck; }
    uint8_t ditherMask() const { return _enabled ? _ditherMask : 0; }
    uint8_t pwrNegQ4() const { return _pwrNegQ4; }
    uint8_t pwrPosQ4() const { return _pwrPosQ4; }
    uint8_t preambleJitter() const { return _preambleJitter; }
    uint16_t cfMaxHz() const { return _cfMaxHz; }

  private:
    /// Persisted state.  Stored in NVS namespace "rffi"; cleared by
    /// CLEAR_CONFIG.  The regulatory-ack flag persists separately so
    /// reboot-then-ENABLE works without re-acking.
    bool     _enabled        = false;
    uint8_t  _ditherMask     = 0;     // bit0=power, bit1=preamble, bit2=CF
    uint8_t  _pwrNegQ4       = 0x18;  // 1.5 dB → 24 in Q4
    uint8_t  _pwrPosQ4       = 0x18;
    uint8_t  _preambleJitter = 4;
    uint16_t _cfMaxHz        = 200;
    bool     _regulatoryAck  = false;

    void loadState();
    void saveState();

    void sendEnableAck(const meshtastic_MeshPacket &mp, uint8_t ok);
    void sendDisableAck(const meshtastic_MeshPacket &mp);
    void sendSetParamsAck(const meshtastic_MeshPacket &mp, uint8_t ok);
    void sendStatus(const meshtastic_MeshPacket &mp);
    void sendRegAck(const meshtastic_MeshPacket &mp, uint8_t ok);
};

extern RfFingerprintCountermeasuresModule *rfFingerprintCountermeasuresModule;

/// Opcode constants on port 365.
#define RFFI_CMD_ENABLE          0x01
#define RFFI_CMD_DISABLE         0x02
#define RFFI_CMD_SET_PARAMS      0x03
#define RFFI_CMD_STATUS          0x04
#define RFFI_CMD_REGULATORY_ACK  0x05

/// Magic bytes that follow the REGULATORY_ACK opcode.  Operators paste
/// them in literally to acknowledge "configured TX power is at least
/// 1.5 dB below regional max"; firmware will not engage the dithers
/// without this gate.
#define RFFI_REG_ACK_MAGIC0      0xCE
#define RFFI_REG_ACK_MAGIC1      0x52
