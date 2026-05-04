// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 The Official Mesh Admin

#include "configuration.h"
#ifdef ARCH_ESP32

#include "MultiWifiModule.h"
#include "MeshService.h"
#include "NodeDB.h"
#include "PrivatePortnums.h"
#include "Router.h"
#include "main.h"
#include "mesh/wifi/MultiWifi.h"
#include "mesh/wifi/WiFiAPClient.h"
#include <WiFi.h>

MultiWifiModule *multiWifiModule;

MultiWifiModule::MultiWifiModule()
    : SinglePortModule("MultiWifi", (meshtastic_PortNum)PORTNUM_MULTI_WIFI)
{
    isPromiscuous = false;
    loopbackOk = false;
}

ProcessMessage MultiWifiModule::handleReceived(const meshtastic_MeshPacket &mp)
{
    if (mp.to != nodeDB->getNodeNum())
        return ProcessMessage::CONTINUE;

    if (mp.decoded.payload.size < 1) {
        LOG_WARN("MultiWifi: empty payload, ignoring");
        return ProcessMessage::STOP;
    }

    uint8_t cmd = mp.decoded.payload.bytes[0];

    switch (cmd) {

    case MULTI_WIFI_CMD_ADD: {
        // Payload: [0x01, ssid[33], psk[65]] — total 99 bytes minimum
        if (mp.decoded.payload.size < 99) {
            LOG_WARN("MultiWifi: ADD payload too short (%u < 99), ignoring", mp.decoded.payload.size);
            break;
        }
        const uint8_t *p = mp.decoded.payload.bytes;
        char ssid[33], psk[65];
        memcpy(ssid, p + 1, 32); ssid[32] = '\0';
        memcpy(psk,  p + 34, 64); psk[64] = '\0';

        int slot = multiWifi.addExtra(ssid, psk);
        LOG_INFO("MultiWifi: ADD ssid='%s' → slot %d", ssid, slot);

        meshtastic_MeshPacket *reply = router->allocForSending();
        if (!reply) {
            LOG_WARN("MultiWifi: packet pool exhausted");
            break;
        }
        reply->decoded.portnum = (meshtastic_PortNum)PORTNUM_MULTI_WIFI;
        reply->decoded.request_id = mp.id;
        reply->to = getFrom(&mp);
        reply->decoded.payload.bytes[0] = MULTI_WIFI_CMD_ADD;
        reply->decoded.payload.bytes[1] = (slot == -1) ? 0xFF : (uint8_t)slot;
        reply->decoded.payload.bytes[2] = (uint8_t)multiWifi.extraCount();
        reply->decoded.payload.size = 3;
        service->sendToPhone(reply);
        break;
    }

    case MULTI_WIFI_CMD_REMOVE: {
        if (mp.decoded.payload.size < 2) {
            LOG_WARN("MultiWifi: REMOVE payload too short, ignoring");
            break;
        }
        int slot = mp.decoded.payload.bytes[1];
        LOG_INFO("MultiWifi: REMOVE slot %d", slot);
        multiWifi.removeExtra(slot);
        break;
    }

    case MULTI_WIFI_CMD_LIST: {
        // Reply: [0x03, totalCount, primary_ssid[33], extra0_ssid[33], extra1_ssid[33], extra2_ssid[33]]
        // = 2 + 4*33 = 134 bytes
        meshtastic_MeshPacket *reply = router->allocForSending();
        if (!reply) {
            LOG_WARN("MultiWifi: packet pool exhausted");
            break;
        }
        reply->decoded.portnum = (meshtastic_PortNum)PORTNUM_MULTI_WIFI;
        reply->decoded.request_id = mp.id;
        reply->to = getFrom(&mp);

        uint8_t *out = reply->decoded.payload.bytes;
        out[0] = MULTI_WIFI_CMD_LIST;
        out[1] = (uint8_t)multiWifi.totalCount();

        // Primary SSID from protobuf config (slot 0)
        memset(out + 2, 0, 33);
        strncpy((char *)(out + 2), config.network.wifi_ssid, 32);

        // Extras (slots 1–3)
        for (int i = 0; i < MULTI_WIFI_MAX_EXTRA; i++) {
            uint8_t *dest = out + 2 + 33 + i * 33;
            memset(dest, 0, 33);
            if (i < multiWifi.extraCount())
                strncpy((char *)dest, multiWifi.getSsid(i), 32);
        }
        reply->decoded.payload.size = 2 + 33 * (1 + MULTI_WIFI_MAX_EXTRA); // 2 + 132 = 134
        service->sendToPhone(reply);
        break;
    }

    case MULTI_WIFI_CMD_STATUS: {
        bool connected = WiFi.isConnected();
        int8_t rssi = connected ? (int8_t)WiFi.RSSI() : 0;

        // Determine which slot we're connected to by matching SSID
        uint8_t activeSlot = 0xFF;
        if (connected) {
            String currentSsid = WiFi.SSID();
            if (currentSsid == config.network.wifi_ssid) {
                activeSlot = 0;
            } else {
                for (int i = 0; i < multiWifi.extraCount(); i++) {
                    if (currentSsid == multiWifi.getSsid(i)) {
                        activeSlot = (uint8_t)(i + 1);
                        break;
                    }
                }
            }
        }

        meshtastic_MeshPacket *reply = router->allocForSending();
        if (!reply) {
            LOG_WARN("MultiWifi: packet pool exhausted");
            break;
        }
        reply->decoded.portnum = (meshtastic_PortNum)PORTNUM_MULTI_WIFI;
        reply->decoded.request_id = mp.id;
        reply->to = getFrom(&mp);
        reply->decoded.payload.bytes[0] = MULTI_WIFI_CMD_STATUS;
        reply->decoded.payload.bytes[1] = connected ? 1 : 0;
        reply->decoded.payload.bytes[2] = activeSlot;
        reply->decoded.payload.bytes[3] = (uint8_t)rssi;
        reply->decoded.payload.bytes[4] = multiWifi.openFallbackEnabled() ? 1 : 0;
        reply->decoded.payload.size = 5;

        LOG_INFO("MultiWifi: STATUS connected=%d slot=%d rssi=%d ofb=%d",
                 connected, activeSlot, rssi, multiWifi.openFallbackEnabled());
        service->sendToPhone(reply);
        break;
    }

    case MULTI_WIFI_CMD_CLEAR:
        LOG_INFO("MultiWifi: CLEAR_ALL");
        multiWifi.clearAll();
        break;

    case MULTI_WIFI_CMD_SET_OPEN_FALLBACK: {
        if (mp.decoded.payload.size < 2) {
            LOG_WARN("MultiWifi: SET_OPEN_FALLBACK payload too short, ignoring");
            break;
        }
        bool enabled = mp.decoded.payload.bytes[1] != 0;
        LOG_INFO("MultiWifi: SET_OPEN_FALLBACK %d", enabled ? 1 : 0);
        multiWifi.setOpenFallbackEnabled(enabled);
        break;
    }

    case MULTI_WIFI_CMD_GET_OPEN_FALLBACK: {
        meshtastic_MeshPacket *reply = router->allocForSending();
        if (!reply) {
            LOG_WARN("MultiWifi: packet pool exhausted");
            break;
        }
        reply->decoded.portnum = (meshtastic_PortNum)PORTNUM_MULTI_WIFI;
        reply->decoded.request_id = mp.id;
        reply->to = getFrom(&mp);
        reply->decoded.payload.bytes[0] = MULTI_WIFI_CMD_GET_OPEN_FALLBACK;
        reply->decoded.payload.bytes[1] = multiWifi.openFallbackEnabled() ? 1 : 0;
        reply->decoded.payload.size = 2;
        service->sendToPhone(reply);
        break;
    }

    default:
        LOG_WARN("MultiWifi: unknown cmd 0x%02x, ignoring", cmd);
        break;
    }

    return ProcessMessage::STOP;
}

#endif // ARCH_ESP32
