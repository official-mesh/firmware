// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 The Official Mesh Admin

#pragma once

#include "Observer.h"
#include "PrivatePortnums.h"
#include "SinglePortModule.h"
#include "concurrency/OSThread.h"

/// Command byte: enable cover traffic
#define CT_CMD_ENABLE 0x01
/// Command byte: disable cover traffic
#define CT_CMD_DISABLE 0x02
/**
 * Command byte: set interval.
 *   payload[1-2] = interval_secs (little-endian uint16, minimum 5)
 * The actual inter-packet gap is interval_secs ± 20% to avoid a periodic fingerprint.
 */
#define CT_CMD_SET_PARAMS 0x03
/**
 * Command byte: query status.
 * Reply (4 bytes):
 *   byte[0]   = enabled (1) or disabled (0)
 *   bytes[1-2] = interval_secs (little-endian uint16)
 *   byte[3]   = 0 (reserved)
 */
#define CT_CMD_STATUS 0x04

/// Minimum permitted interval in seconds (prevents accidental self-flood)
#define CT_MIN_INTERVAL_SECS 5

/**
 * CoverTrafficModule — periodic injection of encrypted dummy packets to raise the
 * noise floor against traffic-analysis attacks.
 *
 * At each interval (randomized ±20%), broadcasts an encrypted packet on the primary
 * channel with a random payload (4–32 bytes) and portnum PORTNUM_COVER_TRAFFIC (355).
 * Other nodes with this firmware silently discard cover packets on receipt; stock
 * Meshtastic nodes see an unknown portnum and discard without display side-effects.
 * From the radio layer the packets are indistinguishable from real mesh traffic.
 *
 * Controlled via packets on portnum PORTNUM_COVER_TRAFFIC (355).
 * Config persisted across reboots on ESP32 (Preferences) and NRF52 (flash file).
 */
class CoverTrafficModule : public SinglePortModule,
                           public Observable<const UIFrameEvent *>,
                           private concurrency::OSThread
{
  public:
    CoverTrafficModule();

    bool isEnabled() const { return _enabled; }
    uint16_t getIntervalSecs() const { return _intervalSecs; }

    virtual ProcessMessage handleReceived(const meshtastic_MeshPacket &mp) override;

    virtual Observable<const UIFrameEvent *> *getUIFrameObservable() override { return this; }

#if HAS_SCREEN
    virtual bool wantUIFrame() override { return _enabled; }
    virtual void drawFrame(OLEDDisplay *display, OLEDDisplayUiState *state, int16_t x, int16_t y) override;
#endif

  protected:
    virtual int32_t runOnce() override;

  private:
    bool _enabled = false;
    uint16_t _intervalSecs = 300; ///< Default: one packet every 5 minutes

    void loadState();
    void saveState();
    void notifyScreen();
    void sendCoverPacket();

    /// Returns the next interval in ms, randomized ±20%.
    int32_t nextIntervalMs() const;
};

extern CoverTrafficModule *coverTrafficModule;
