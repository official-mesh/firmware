// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 The Official Mesh Admin

#pragma once

#include <stdint.h>

/**
 * Wire-format-compatible FSK config. Used by FskSideChannelModule (port 362)
 * to configure the radio for non-LoRa GFSK transmissions and reception.
 *
 * The on-the-wire CONFIGURE payload is a single 0x01 opcode byte followed
 * by this struct, packed in little-endian (matches the natural layout on
 * every supported MCU).  Total command payload: 33 bytes.
 *
 * Both SX1262 and LR1110 expose this configuration surface via RadioLib's
 * shared physical-layer API; only the begin* call signature differs
 * between the two chip families.
 */
#pragma pack(push, 1)
struct FskParams {
    uint32_t freqHz;       ///< exact carrier frequency in Hz; 0 = use the LoRa-config frequency
    uint32_t bitrateBps;   ///< 600 .. 300000
    uint32_t freqDevHz;    ///< 0 .. 200000
    uint32_t rxBwHz;       ///< must match a discrete RadioLib RX bandwidth value
    uint16_t preambleBits; ///< 1 .. 65535
    int8_t powerDbm;       ///< TX power in dBm (chip-clamped)
    uint8_t syncWordLen;   ///< 1 .. 8 — bytes of syncWord that are significant
    uint8_t syncWord[8];   ///< up to 8 sync bytes; only the first syncWordLen bytes are used
    uint8_t flags;         ///< bit0 = whitening, bit1 = CRC, bits 2..7 reserved
    uint8_t reserved[3];   ///< padding to 32 bytes
};
#pragma pack(pop)

static_assert(sizeof(FskParams) == 32, "FskParams must be 32 bytes packed for wire format");

/// Sane defaults — match RadioLib's beginFSK / beginGFSK defaults.
/// 4.8 kbps, 5 kHz deviation, 156.2 kHz RX bandwidth, 16-bit preamble,
/// +10 dBm power, 2-byte sync word 0x12 0xAD, no whitening, no CRC.
inline FskParams fskDefaultParams()
{
    FskParams p = {};
    p.freqHz = 0; // 0 sentinel = use the LoRa-config frequency
    p.bitrateBps = 4800;
    p.freqDevHz = 5000;
    p.rxBwHz = 156200;
    p.preambleBits = 16;
    p.powerDbm = 10;
    p.syncWordLen = 2;
    p.syncWord[0] = 0x12;
    p.syncWord[1] = 0xAD;
    p.flags = 0;
    return p;
}

#define FSK_FLAG_WHITENING (1u << 0)
#define FSK_FLAG_CRC       (1u << 1)
