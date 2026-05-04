// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 The Official Mesh Admin

#pragma once

#include "Observer.h"
#include "PrivatePortnums.h"
#include "SinglePortModule.h"

/// Command byte: enable hop obfuscation
#define HOP_OBF_CMD_ENABLE 0x01
/// Command byte: disable hop obfuscation
#define HOP_OBF_CMD_DISABLE 0x02
/**
 * Command byte: set probability parameters.
 *   payload[1] = free_hop_chance  (0-100, percent)
 *   payload[2] = double_hop_chance (0-100, percent)
 * Constraint: free_hop_chance + double_hop_chance <= 100
 */
#define HOP_OBF_CMD_SET_PARAMS 0x03
/**
 * Command byte: query status.
 * Reply (4 bytes):
 *   byte[0] = enabled (1) or disabled (0)
 *   byte[1] = free_hop_chance  (0-100)
 *   byte[2] = double_hop_chance (0-100)
 *   byte[3] = 0 (reserved)
 */
#define HOP_OBF_CMD_STATUS 0x04

/**
 * HopObfuscationModule — probabilistic hop-count noise to defeat hop-distance triangulation attacks.
 *
 * When enabled, each rebroadcast applies a single random draw to decide the hop_limit delta:
 *   - With free_hop_chance %  probability: hop_limit is NOT decremented (free hop)
 *   - With double_hop_chance % probability: hop_limit is decremented TWICE
 *   - Otherwise (remaining probability): normal single decrement
 *
 * Constraint: free_hop_chance + double_hop_chance <= 100
 *
 * Controlled via packets on portnum PORTNUM_HOP_OBFUSCATION (353) with single-byte commands.
 * Config persisted across reboots on ESP32 (Preferences) and NRF52 (flash file).
 *
 * Displays a status frame on devices with a screen when enabled.
 */
class HopObfuscationModule : public SinglePortModule, public Observable<const UIFrameEvent *>
{
  public:
    HopObfuscationModule();

    /**
     * Returns true if hop obfuscation is currently enabled.
     * Reads from persistent storage on first call, then caches in-memory.
     */
    bool isEnabled() const { return _enabled; }

    /// Returns free-hop chance (0-100 percent).
    uint8_t getFreeHopChance() const { return _freeHopChance; }

    /// Returns double-hop chance (0-100 percent).
    uint8_t getDoubleHopChance() const { return _doubleHopChance; }

    virtual ProcessMessage handleReceived(const meshtastic_MeshPacket &mp) override;

    virtual Observable<const UIFrameEvent *> *getUIFrameObservable() override { return this; }

#if HAS_SCREEN
    virtual bool wantUIFrame() override { return _enabled; }
    virtual void drawFrame(OLEDDisplay *display, OLEDDisplayUiState *state, int16_t x, int16_t y) override;
#endif

  private:
    bool _enabled = false;
    uint8_t _freeHopChance = 20;   ///< Default: 20% free-hop probability
    uint8_t _doubleHopChance = 10; ///< Default: 10% double-hop probability

    void loadState();
    void saveState();

    void applyEnable();
    void applyDisable();
    void applySetParams(uint8_t freeHop, uint8_t doubleHop);

    void notifyScreen();
};

extern HopObfuscationModule *hopObfuscationModule;
