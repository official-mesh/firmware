// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 The Official Mesh Admin

#pragma once
#include "configuration.h"

#if defined(MDB_DUALBOOT) && defined(MDB_NET_OTA_HEADLESS)

#include "SinglePortModule.h"

// Wire-format command bytes (request/reply discriminator on byte[0]).
#define MDB_CTRL_CMD_SET_WIFI           0x01  // request
#define MDB_CTRL_CMD_REQUEST_NET_FLASH  0x02  // request
#define MDB_CTRL_RPLY_SET_WIFI          0x81  // reply (ack with status)
#define MDB_CTRL_RPLY_REQUEST_NET_FLASH 0x82  // reply ONLY on failure

// Status codes returned in reply byte[1].
#define MDB_CTRL_STATUS_OK                  0
#define MDB_CTRL_STATUS_NVS_WRITE_FAILED    1
#define MDB_CTRL_STATUS_BAD_REQUEST         2  // truncated body / bad lengths / empty ssid
#define MDB_CTRL_STATUS_FORBIDDEN_VIA_MESH  3  // command arrived over LoRa-mesh / MQTT

/**
 * DualbootControlModule — port 368.
 *
 * Operator command surface for triggering the dualboot selector's net-OTA
 * mode from a host-side Meshtastic client. Persists STA WiFi creds to the
 * shared `nvs_sel` partition (read by the selector on next boot) and
 * optionally sets `nf_pending` + reboots, opening a TCP/5050 listen window
 * inside the selector.
 *
 * See PRIVATE_PORTS.md for the wire protocol. Accepts only packets
 * addressed directly to this node.
 */
class DualbootControlModule : public SinglePortModule
{
  public:
    DualbootControlModule();
    virtual ProcessMessage handleReceived(const meshtastic_MeshPacket &mp) override;
};

extern DualbootControlModule *dualbootControlModule;

#endif // MDB_DUALBOOT && MDB_NET_OTA_HEADLESS
