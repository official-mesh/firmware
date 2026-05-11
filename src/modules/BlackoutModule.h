// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 The Official Mesh Admin

#pragma once

#include "PrivatePortnums.h"
#include "SinglePortModule.h"

/// Command byte: enable blackout (mute all LoRa TX).
///   payload[1] = sticky (0 or 1; if 1 the flag is persisted and survives reboot).
#define BLACKOUT_CMD_ENABLE 0x01

/// Command byte: disable blackout (resume normal TX).
///   payload[1] = sticky (0 or 1; if 1 the persisted flag is also cleared so the
///                        device boots unmuted even if a prior sticky enable is on flash).
#define BLACKOUT_CMD_DISABLE 0x02

/**
 * Command byte: query status.
 * Reply (2 bytes):
 *   byte[0] = enabled  (1 if blackout active, else 0)
 *   byte[1] = sticky   (1 if the enabled state is also persisted to NVS, else 0)
 */
#define BLACKOUT_CMD_STATUS 0x04

/**
 * BlackoutModule — radio-silent mode.  When enabled, every outbound LoRa packet
 * is dropped at the TX gate in RadioLibInterface::send().  Own-traffic
 * (NodeInfo, position, telemetry, neighbourinfo, user text) and routed
 * rebroadcasts are all suppressed.  RX is untouched: the radio keeps listening
 * and packets still flow up to the phone / host.
 *
 * Two intensities:
 *   • Runtime (default): flips a RAM flag only; a reboot returns the device to
 *     its persisted state.  Use for tactical "shut up now, might reboot into
 *     normal ops later."
 *   • Sticky: same plus persist to NVS so the device comes back up silent after
 *     any reboot.  Cleared only by an explicit DISABLE with sticky=1.
 *
 * Paired with meshbot's `/blackout` command (`_push_firmware_blackout` in
 * `meshbot.py` sends these commands).  The host-side gate already suppresses
 * meshbot-originated TX on its own — this module closes the gap for firmware
 * beacons (NodeInfo, position, telemetry, neighbourinfo) and routed
 * rebroadcasts, which the host never sees.
 *
 * Controlled via packets on portnum PORTNUM_BLACKOUT (360).
 * Config persisted across reboots on ESP32 (Preferences) and NRF52 (flash file).
 */
class BlackoutModule : public SinglePortModule
{
  public:
    BlackoutModule();

    /// True while LoRa TX should be dropped at the radio gate.
    bool isActive() const { return _enabled; }

    /// True if the active state is persisted to NVS.
    bool isSticky() const { return _sticky; }

    /// Programmatically engage / release a transient runtime mute.  Used by
    /// cooperator modules that need to silence the TX path for the duration
    /// of an internal operation — e.g. RawRecvControlModule's multi-SF scan
    /// (port 358 cap-hi bit 2).  Never sets ``_sticky`` and never persists.
    /// Returns the previous active state so the caller can restore it.
    bool setRuntimeMute(bool muted)
    {
        const bool prev = _enabled;
        _enabled = muted;
        return prev;
    }

    /// Programmatically engage / release blackout in its sticky form — equivalent
    /// to a wire BLACKOUT_CMD_ENABLE/DISABLE with sticky=1.  Used by cooperator
    /// modules that act on the operator's behalf without going through the wire,
    /// e.g. PanicButtonModule (port 367).  When ``active`` is true the persisted
    /// flag is set so a reboot comes up still muted; when ``active`` is false the
    /// persisted flag is cleared so a reboot comes up unmuted.
    void setStickyState(bool active);

    virtual ProcessMessage handleReceived(const meshtastic_MeshPacket &mp) override;

  private:
    bool _enabled = false;
    bool _sticky = false;

    void loadState();
    void saveState();
    void clearPersistedState();
    void sendStatus(const meshtastic_MeshPacket &mp);
};

extern BlackoutModule *blackoutModule;
