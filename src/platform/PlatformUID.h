// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 The Official Mesh Admin

#pragma once

#include <stddef.h>
#include <stdint.h>

// Maximum width of any platform's immutable hardware ID. STM32WL is the widest
// at 96 bits / 12 bytes; this gives a comfortable upper bound for callers.
#define PLATFORM_UID_MAX_BYTES 16

/**
 * Returns the width in bytes of the platform's factory-burned, immutable
 * hardware identifier (OTP eFuse / FICR / unique-board-id), and writes the
 * bytes into out[]. Returns 0 if no immutable ID surface is available on this
 * platform (Portduino / native test builds).
 *
 * The value survives reflash, PrivacyMode runtime-MAC rewrite, and any other
 * software-controllable state. It is the canonical inventory key.
 *
 * out[] must be at least PLATFORM_UID_MAX_BYTES.
 *
 * Per-platform widths:
 *   ESP32 (all variants) : 6 bytes (48-bit eFuse MAC)
 *   nRF52840             : 8 bytes (64-bit FICR DEVICEID)
 *   RP2040 / RP2350      : 8 bytes (64-bit pico_unique_board_id)
 *   STM32WL              : 12 bytes (96-bit HAL UID)
 *   Portduino / other    : 0 bytes (no surface)
 */
size_t getHardwareInventoryID(uint8_t out[PLATFORM_UID_MAX_BYTES]);
