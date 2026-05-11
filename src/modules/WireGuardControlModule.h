// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 The Official Mesh Admin

#pragma once
#include "configuration.h"

#if HAS_WIREGUARD

#include "Observer.h"
#include "SinglePortModule.h"

#define WG_CTRL_CMD_ENABLE       0x01
#define WG_CTRL_CMD_DISABLE      0x02
#define WG_CTRL_CMD_STATUS       0x03
#define WG_CTRL_CMD_SET_CONFIG   0x04
#define WG_CTRL_CMD_GET_CONFIG   0x05
#define WG_CTRL_CMD_CLEAR_CONFIG 0x06

/**
 * WireGuardControlModule — port 359.
 *
 * Configure and control the on-device WireGuard client.  See
 * PRIVATE_PORTS.md for the wire protocol.  Accepts only packets
 * addressed directly to this node.
 */
class WireGuardControlModule : public SinglePortModule, public Observable<const UIFrameEvent *>
{
  public:
    WireGuardControlModule();
    virtual ProcessMessage handleReceived(const meshtastic_MeshPacket &mp) override;

    virtual Observable<const UIFrameEvent *> *getUIFrameObservable() override { return this; }

    // Toggle the tunnel from the on-device menu.  Returns false if no config
    // is persisted (nothing to enable).  Enable also flips the default-route
    // flag on, so the tunnel takes over the system default route on bringup.
    bool setEnabledFromUI(bool enabled);

#if HAS_SCREEN
    virtual bool wantUIFrame() override;
    virtual void drawFrame(OLEDDisplay *display, OLEDDisplayUiState *state, int16_t x, int16_t y) override;
#endif

  private:
    void notifyScreen();
};

extern WireGuardControlModule *wireGuardControlModule;

#endif // HAS_WIREGUARD
