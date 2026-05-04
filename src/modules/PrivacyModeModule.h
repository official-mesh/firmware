// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 The Official Mesh Admin

#pragma once

#include "configuration.h"
#include "SinglePortModule.h"

/// Command byte: enable privacy mode (schedules reboot)
#define PRIVACY_CMD_ENABLE 0x01
/// Command byte: disable privacy mode (restores original identity, schedules reboot)
#define PRIVACY_CMD_DISABLE 0x02
/// Command byte: rotate privacy identity without rebooting (requires privacy mode active).
///   Reply (12 bytes): byte 0 = 0x03, bytes 1-4 = new node num (LE), bytes 5-10 = new MAC,
///   byte 11 = new hw_model.
#define PRIVACY_CMD_ROTATE 0x03
/// Command byte: query status — module replies with a 12-byte packet to the phone:
///   byte 0: enabled (1) or disabled (0)
///   bytes 1-4: current node number (little-endian uint32)
///   bytes 5-10: current MAC address (6 bytes)
///   byte 11: current hw_model (meshtastic_HardwareModel enum value)
#define PRIVACY_CMD_STATUS 0x04
/// Command byte: assume a specific identity (node number + keypair + hw_model + MAC).
///   Intended for alias shifting: pre-loading the identity of another node.
///   Requires privacy mode active. Payload layout (121 bytes full; 115-byte legacy still accepted):
///     byte  0      : 0x05 (this command)
///     bytes 1-4    : desired node number (little-endian uint32); 0 → generate random
///     bytes 5-36   : private key (32 bytes); all-zero → generate random keypair
///     bytes 37-68  : public key  (32 bytes); all-zero → generate random keypair
///     byte  69     : hw_model (meshtastic_HardwareModel enum value); 0 → generate random
///     bytes 70-109 : long_name  (40 bytes, null-terminated); all-zero → derive from node num
///     bytes 110-114: short_name  (5 bytes, null-terminated); all-zero → derive from node num
///     bytes 115-120: MAC address  (6 bytes); all-zero or absent → generate random  ← NEW
///   Reply (12 bytes): byte 0 = 0x05, bytes 1-4 = new node num (LE), bytes 5-10 = new MAC,
///   byte 11 = new hw_model.
#define PRIVACY_CMD_SET_IDENTITY 0x05
/// Command byte: set hop-obfuscation weight table.
///   payload[0] = 0x06, payload[1-4] = weights for apparent hops consumed {0,1,2,3}.
///   A weight of 0 disables that hop offset. All-zero is rejected (no reply sent).
///   No reply is sent on success; the weights take effect immediately and are persisted.
#define PRIVACY_CMD_SET_HOP_WEIGHTS 0x06
/// Command byte: set the relay-attribution sampling window (seconds).
///   payload[0]    = 0x07
///   payload[1-2]  = window_secs (little-endian uint16; 0 = disable randomisation)
///   Reply (3 bytes): byte 0 = 0x07, bytes 1-2 = window_secs actually applied (LE uint16).
///   See DESIGN_RELAY_ATTRIBUTION.md.
#define PRIVACY_CMD_SET_RELAY_ATTRIBUTION_WINDOW 0x07

/**
 * PrivacyModeModule — portnum-based privacy mode control.
 *
 * Listens on portnum PORTNUM_PRIVACY_MODE (351) for command packets addressed
 * directly to this node.  Accepts packets arriving via the local serial
 * interface or from a trusted RF admin channel.
 *
 * Protocol (see the PRIVACY_CMD_* defines above for payload/reply layouts):
 *   0x01 ENABLE              — schedules reboot in 3 s
 *   0x02 DISABLE             — schedules reboot in 3 s
 *   0x03 ROTATE              — live identity rotation, no reboot
 *   0x04 STATUS              — 12-byte reply to phone
 *   0x05 SET_IDENTITY        — assume a fully specified identity
 *   0x06 SET_HOP_WEIGHTS     — configure hop-start obfuscation distribution
 *   0x07 SET_RELAY_ATTRIBUTION_WINDOW — configure relay_node sampling window
 *
 * Full reference: PRIVATE_PORTS.md (port 351).
 *
 * Available on all platforms that support the NodeDB privacy API (ESP32 and
 * NRF52).  The HTTP REST endpoints remain the primary interface on ESP32;
 * this module provides equivalent control on NRF52 (e.g. tracker-t1000-e)
 * where no HTTP stack is present.
 */
class PrivacyModeModule : public SinglePortModule
{
  public:
    PrivacyModeModule();

    virtual ProcessMessage handleReceived(const meshtastic_MeshPacket &mp) override;
};

extern PrivacyModeModule *privacyModeModule;
