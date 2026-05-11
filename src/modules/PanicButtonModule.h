// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 The Official Mesh Admin

#pragma once

#include "Observer.h"
#include "PrivatePortnums.h"
#include "SinglePortModule.h"
#include "concurrency/OSThread.h"
#include "input/InputBroker.h"

/// Command byte: ARM — programmatic equivalent of the 7-click panic gesture.
/// Begins a 3-second PENDING countdown, abortable by any subsequent button
/// event (or an explicit ABORT command).  No-op when already PENDING/ENGAGED.
#define PANIC_CMD_ARM 0x01

/// Command byte: ABORT — cancel an in-flight PENDING countdown.  No-op if
/// the module is not currently PENDING.
#define PANIC_CMD_ABORT 0x02

/// Command byte: DISARM — exit the post-commit ENGAGED state.  Clears the
/// sticky blackout flag so the device transmits again and a reboot comes up
/// unmuted.  The rotated privacy identity is **not** undone — once a
/// rotation is committed it cannot be reversed (the previous identity has
/// no path back).
#define PANIC_CMD_DISARM 0x03

/**
 * Command byte: STATUS — query module state.
 *
 * Reply (4 bytes):
 *   byte[0] = 0x04
 *   byte[1] = state (0=IDLE, 1=PENDING, 2=ENGAGED)
 *   byte[2] = pending_seconds_remaining (0 unless state == PENDING)
 *   byte[3] = blackout_sticky (mirror of BlackoutModule::isSticky() — useful
 *             for clients that want to confirm the post-commit gate is set)
 */
#define PANIC_CMD_STATUS 0x04

/// PENDING countdown duration in milliseconds.
#define PANIC_PENDING_MSEC 3000

/// Banner durations on the screen.
#define PANIC_BANNER_PENDING_MSEC 3500
#define PANIC_BANNER_ENGAGED_MSEC 4000
#define PANIC_BANNER_ABORTED_MSEC 2000
#define PANIC_BANNER_DISARMED_MSEC 3000

/**
 * PanicButtonModule — operator-deliberate "burn current identity, cease all
 * transmissions" primitive, selectable from the device itself without a
 * companion app.  Intended for screen-and-button devices (T-Beam, Heltec V3/V4,
 * T1000-E ESP32) where the button is the only input surface available when
 * the operator is acting under pressure.
 *
 * Trigger surfaces (any of):
 *   • A 7-click of the user button (handled in `ButtonThread.cpp`).
 *   • A wire-protocol PANIC_CMD_ARM packet on portnum 367 (companion app or
 *     remote control).
 *
 * Three-state machine:
 *   IDLE     → no panic in progress.
 *   PENDING  → 3-second abort window after the trigger.  Any input event
 *              (button press, keyboard) cancels and returns to IDLE.  After
 *              the window elapses, commit fires.
 *   ENGAGED  → commit done.  The privacy identity has been rotated (live, no
 *              reboot), and BlackoutModule has been put into sticky-on so the
 *              device is RF-silent and stays silent across reboots.
 *
 * Persistence: the IDLE↔ENGAGED transition is persisted (ESP32 Preferences key
 * `panicEng`, NRF52 `/prefs/panic.dat`).  A device reboots into ENGAGED if it
 * was committed before the reset; companion software can then issue
 * PANIC_CMD_DISARM to lift the blackout when conditions allow.  PENDING is
 * RAM-only — a reboot during the abort window cancels.
 *
 * Exit: PANIC_CMD_DISARM clears the ENGAGED state and the blackout sticky.
 * The rotated identity is not restored — that's the point of the rotation.
 *
 * Controlled via packets on portnum PORTNUM_PANIC_BUTTON (367).
 */
class PanicButtonModule : public SinglePortModule, private concurrency::OSThread
{
  public:
    enum State : uint8_t { IDLE = 0, PENDING = 1, ENGAGED = 2 };

    PanicButtonModule();

    State getState() const { return _state; }

    /// Begin the PENDING countdown.  Called from `ButtonThread.cpp` on the
    /// 7-click gesture, and from the PANIC_CMD_ARM wire opcode.  No-op when
    /// already PENDING or ENGAGED — re-arming a pending or live panic is
    /// not a meaningful operation.
    void triggerPanic();

    /// Cancel a PENDING countdown.  No-op if not currently PENDING.
    void abort();

    /// Exit ENGAGED: clear blackout sticky, restore normal TX.  No-op if not
    /// currently ENGAGED.  The rotated privacy identity is not restored.
    void disarm();

    virtual ProcessMessage handleReceived(const meshtastic_MeshPacket &mp) override;

  protected:
    virtual int32_t runOnce() override;

  private:
    State _state = IDLE;
    uint32_t _armAtMsec = 0;

    CallbackObserver<PanicButtonModule, const InputEvent *> _inputObserver =
        CallbackObserver<PanicButtonModule, const InputEvent *>(this, &PanicButtonModule::handleInputEvent);

    /// InputBroker observer — fires on every input event.  When state ==
    /// PENDING, any event triggers an abort.  Returns 0 always so other
    /// observers still see the event (no consumption).
    int handleInputEvent(const InputEvent *event);

    /// Apply the ENGAGED transition: rotate privacy identity (no reboot),
    /// engage sticky blackout, persist ENGAGED, banner.
    void commit();

    void loadState();
    void saveState();

    void sendStatus(const meshtastic_MeshPacket &mp);
};

extern PanicButtonModule *panicButtonModule;
