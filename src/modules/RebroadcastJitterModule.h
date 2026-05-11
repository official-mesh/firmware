// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 The Official Mesh Admin

#pragma once

#include "Observer.h"
#include "PrivatePortnums.h"
#include "SinglePortModule.h"

/// Command byte: enable rebroadcast jitter
#define RBJ_CMD_ENABLE 0x01
/// Command byte: disable rebroadcast jitter
#define RBJ_CMD_DISABLE 0x02
/**
 * Command byte: set jitter window.
 *   payload[1] = jitter_ms (0-255)
 * Rebroadcast delay is adjusted by a uniform random value in [-jitter_ms, +jitter_ms],
 * with a minimum floor of 5ms to avoid transmitting before CW backoff starts.
 */
#define RBJ_CMD_SET_PARAMS 0x03
/**
 * Command byte: query status.
 * Reply (3 bytes):
 *   byte[0] = enabled (1) or disabled (0)
 *   byte[1] = jitter_ms (0-255)
 *   byte[2] = 0 (reserved)
 */
#define RBJ_CMD_STATUS 0x04

/**
 * RebroadcastJitterModule — timing jitter on packet rebroadcasts to defeat relay
 * confirmation attacks via transmission-time correlation.
 *
 * When enabled, each rebroadcast is delayed by a uniform random offset in the range
 * [-jitter_ms, +jitter_ms] (floored at 5ms) rather than being queued immediately.
 * This makes it statistically harder for an adversary with synchronized receivers
 * on multiple sides of this node to confirm that a specific inbound packet produced
 * a specific outbound rebroadcast.
 *
 * Controlled via packets on portnum PORTNUM_REBROADCAST_JITTER (354).
 * Config persisted across reboots on ESP32 (Preferences) and NRF52 (flash file).
 */
class RebroadcastJitterModule : public SinglePortModule, public Observable<const UIFrameEvent *>
{
  public:
    RebroadcastJitterModule();

    bool isEnabled() const { return _enabled; }

    /// Returns the jitter half-window in milliseconds (0-255).
    uint8_t getJitterMs() const { return _jitterMs; }

    virtual ProcessMessage handleReceived(const meshtastic_MeshPacket &mp) override;

    virtual Observable<const UIFrameEvent *> *getUIFrameObservable() override { return this; }

#if HAS_SCREEN
    virtual bool wantUIFrame() override { return _enabled; }
    virtual void drawFrame(OLEDDisplay *display, OLEDDisplayUiState *state, int16_t x, int16_t y) override;
#endif

  private:
    bool _enabled = false;
    uint8_t _jitterMs = 50; ///< Default: ±50ms

    void loadState();
    void saveState();
    void notifyScreen();
};

extern RebroadcastJitterModule *rebroadcastJitterModule;
