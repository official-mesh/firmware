// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 The Official Mesh Admin

#pragma once

#include "Observer.h"
#include "PrivatePortnums.h"
#include "SinglePortModule.h"
#include "concurrency/OSThread.h"

#include <deque>

/// Command byte: enable originator TX jitter
#define OTJ_CMD_ENABLE 0x01
/// Command byte: disable originator TX jitter
#define OTJ_CMD_DISABLE 0x02
/**
 * Command byte: set jitter window.
 *   payload[1] = jitter_ms (0-255)
 * Each originated packet is held for a uniform random delay in [0, jitter_ms]
 * before being released to the router. jitter_ms == 0 disables deferral
 * without disabling the module (status reads keep working, no packets are held).
 */
#define OTJ_CMD_SET_PARAMS 0x03
/**
 * Command byte: query status.
 * Reply (2 bytes):
 *   byte[0] = enabled (1) or disabled (0)
 *   byte[1] = jitter_ms (0-255)
 */
#define OTJ_CMD_STATUS 0x04

/// Maximum packets held in the defer queue. New originated packets that arrive
/// while the queue is full fall through immediately (no jitter applied) — we
/// would rather lose the privacy property than drop the user's packet.
#define OTJ_MAX_DEFERRED 8

/**
 * OriginatorTxJitterModule — pre-TX timing jitter on packets we originate, to
 * defeat correlation between a local user action (button press, message send,
 * scheduled telemetry) and the over-the-air emission an observer sees.
 *
 * When enabled with `jitter_ms > 0`, every packet for which `isFromUs(p)` is
 * true is held in a small RAM-only queue for a uniform random delay in
 * [0, jitter_ms] before being released to `Router::send()`. Pre-flight work
 * inside `Router::sendLocal` (loopback to local apps, channel resolution,
 * hop_limit defaulting) happens immediately on the original call; only the
 * over-the-air dispatch is deferred.
 *
 * Sibling to RebroadcastJitterModule (354) which jitters relayed packets.
 *
 * Controlled via packets on portnum PORTNUM_ORIGINATOR_JITTER (366).
 * Config persisted across reboots on ESP32 (Preferences) and NRF52 (flash file).
 * The defer queue itself is RAM-only — packets held at reboot are lost, which
 * is the same outcome upstream Meshtastic produces for any in-flight TX.
 */
class OriginatorTxJitterModule : public SinglePortModule,
                                 public Observable<const UIFrameEvent *>,
                                 private concurrency::OSThread
{
  public:
    OriginatorTxJitterModule();
    virtual ~OriginatorTxJitterModule();

    bool isEnabled() const { return _enabled; }

    /// Returns the maximum jitter delay in milliseconds (0-255).
    uint8_t getJitterMs() const { return _jitterMs; }

    /**
     * Take ownership of an originated packet and defer its release to
     * `Router::send()` by a uniform random delay in [0, jitter_ms].
     *
     * Returns true if the packet was queued (caller must not free it).
     * Returns false if the module is disabled, jitter_ms == 0, or the queue
     * is full — in which case the caller proceeds to send normally.
     */
    bool maybeDefer(meshtastic_MeshPacket *p);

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
    uint8_t _jitterMs = 100; ///< Default: up to +100ms

    struct DeferredPacket {
        meshtastic_MeshPacket *packet;
        uint32_t sendAfterMsec;
    };
    std::deque<DeferredPacket> _deferred;

    void loadState();
    void saveState();
    void notifyScreen();

    /// Wake runOnce at the soonest pending entry's deadline.
    void rescheduleWake();
};

extern OriginatorTxJitterModule *originatorTxJitterModule;
