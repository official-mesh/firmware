// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 The Official Mesh Admin

#pragma once

#include "PrivatePortnums.h"
#include "SinglePortModule.h"

/**
 * Command byte: query which build-conditional private modules are compiled in.
 * Reply (4 bytes):
 *   byte[0]     = 0x01                  (QUERY response echo)
 *   byte[1]     = PRIVATE_PROTO_VERSION (wire-format version for this fork)
 *   bytes[2..3] = capability bitmap u16 LE — see CAP_BIT_* in PrivatePortnums.h.
 *                Modules that this fork ships unconditionally have no bit; their
 *                presence is implicit in connecting to a build of this fork.
 */
#define CAPABILITIES_CMD_QUERY 0x01

/**
 * CapabilitiesModule — "which build-conditional features do you have?"
 * Responds to a single QUERY opcode on port 350 with a bitmap of the
 * compile-conditional private modules / sub-features in this image.  Modules
 * this fork always ships are not in the bitmap — clients can assume them.
 *
 * Adding a new build-conditional feature means adding a bit here and a
 * compile-time include/guard in Modules.cpp — nothing else changes.
 *
 * Addressed-to-me only; no airtime unless queried.
 */
class CapabilitiesModule : public SinglePortModule
{
  public:
    CapabilitiesModule();

    virtual ProcessMessage handleReceived(const meshtastic_MeshPacket &mp) override;

  private:
    void sendCapabilities(const meshtastic_MeshPacket &mp);
};

extern CapabilitiesModule *capabilitiesModule;
