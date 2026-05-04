// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 The Official Mesh Admin

#pragma once

#include "configuration.h"
#include "SinglePortModule.h"

/**
 * RawSendModule — portnum PORTNUM_RAW_SEND (352), raw LoRa frame injection.
 *
 * Accepts packets addressed directly to this node.  The decoded payload must
 * contain the full on-air LoRa frame laid out exactly as the Meshtastic wire
 * format, so the caller controls every header field and every payload byte:
 *
 *   Bytes  0– 3 : destination NodeNum         (little-endian uint32)
 *   Bytes  4– 7 : source NodeNum              (little-endian uint32, must be != 0)
 *   Bytes  8–11 : packet ID                   (little-endian uint32)
 *   Byte  12    : flags
 *                   bits [2:0] = hop_limit
 *                   bit  [3]   = want_ack
 *                   bit  [4]   = via_mqtt
 *                   bits [7:5] = hop_start
 *   Byte  13    : channel hash
 *   Byte  14    : next_hop  (low byte of next-hop NodeNum)
 *   Byte  15    : relay_node (low byte of relaying NodeNum)
 *   Bytes 16–N  : encrypted / raw body  (0 to 240 bytes)
 *
 * The module passes the reconstructed packet to router->rawSend(), which
 * bypasses duty-cycle enforcement and re-encryption and hands the frame
 * directly to the radio TX queue.  The LoRa hardware always appends its own
 * CRC; there is no way to suppress or modify it from software.
 */
class RawSendModule : public SinglePortModule
{
  public:
    RawSendModule();

    virtual ProcessMessage handleReceived(const meshtastic_MeshPacket &mp) override;
};

extern RawSendModule *rawSendModule;
