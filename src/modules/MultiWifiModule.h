// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 The Official Mesh Admin

#pragma once
#ifdef ARCH_ESP32

#include "SinglePortModule.h"
#include "configuration.h"

#define MULTI_WIFI_CMD_ADD                0x01
#define MULTI_WIFI_CMD_REMOVE             0x02
#define MULTI_WIFI_CMD_LIST               0x03
#define MULTI_WIFI_CMD_STATUS             0x04
#define MULTI_WIFI_CMD_CLEAR              0x05
#define MULTI_WIFI_CMD_SET_OPEN_FALLBACK  0x06
#define MULTI_WIFI_CMD_GET_OPEN_FALLBACK  0x07

/**
 * MultiWifiModule — port 356.
 *
 * Manages up to 3 fallback WiFi networks stored in NVS.  The primary SSID/PSK
 * in config.network is slot 0 (highest priority) and is never touched here.
 * Extras fill slots 1–3 in insertion order.
 *
 * Only accepts packets addressed directly to this node.
 */
class MultiWifiModule : public SinglePortModule
{
  public:
    MultiWifiModule();
    virtual ProcessMessage handleReceived(const meshtastic_MeshPacket &mp) override;
};

extern MultiWifiModule *multiWifiModule;

#endif // ARCH_ESP32
