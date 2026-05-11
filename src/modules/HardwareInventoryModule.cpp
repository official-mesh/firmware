// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 The Official Mesh Admin

#include "HardwareInventoryModule.h"
#include "MeshService.h"
#include "NodeDB.h"
#include "PrivatePortnums.h"
#include "RadioLibInterface.h"
#include "Router.h"
#include "configuration.h"
#include "platform/PlatformUID.h"

HardwareInventoryModule *hardwareInventoryModule;

HardwareInventoryModule::HardwareInventoryModule()
    : SinglePortModule("HardwareInventory", (meshtastic_PortNum)PORTNUM_HARDWARE_INVENTORY)
{
    isPromiscuous = false;
    loopbackOk = false;
}

void HardwareInventoryModule::sendInventoryID(const meshtastic_MeshPacket &mp)
{
    meshtastic_MeshPacket *reply = router->allocForSending();
    if (!reply) {
        LOG_WARN("Inventory: packet pool exhausted, GET_ID reply dropped");
        return;
    }
    reply->decoded.portnum = (meshtastic_PortNum)PORTNUM_HARDWARE_INVENTORY;
    reply->decoded.request_id = mp.id;
    reply->to = getFrom(&mp);

    uint8_t uid[PLATFORM_UID_MAX_BYTES];
    size_t width = getHardwareInventoryID(uid);

    reply->decoded.payload.bytes[0] = INVENTORY_CMD_GET_ID;
    reply->decoded.payload.bytes[1] = (uint8_t)width;
    if (width > 0)
        memcpy(&reply->decoded.payload.bytes[2], uid, width);
    reply->decoded.payload.size = (pb_size_t)(2 + width);

    service->sendToPhone(reply);
    LOG_INFO("Inventory: GET_ID reply (width=%u)", (unsigned)width);
}

void HardwareInventoryModule::sendRadioEUI(const meshtastic_MeshPacket &mp)
{
    meshtastic_MeshPacket *reply = router->allocForSending();
    if (!reply) {
        LOG_WARN("Inventory: packet pool exhausted, GET_RADIO_EUI reply dropped");
        return;
    }
    reply->decoded.portnum = (meshtastic_PortNum)PORTNUM_HARDWARE_INVENTORY;
    reply->decoded.request_id = mp.id;
    reply->to = getFrom(&mp);

    uint8_t eui[8];
    bool ok = (RadioLibInterface::instance != nullptr) && RadioLibInterface::instance->getRadioEUI(eui);

    reply->decoded.payload.bytes[0] = INVENTORY_CMD_GET_RADIO_EUI;
    reply->decoded.payload.bytes[1] = ok ? 8 : 0;
    if (ok)
        memcpy(&reply->decoded.payload.bytes[2], eui, 8);
    reply->decoded.payload.size = (pb_size_t)(ok ? 10 : 2);

    service->sendToPhone(reply);
    LOG_INFO("Inventory: GET_RADIO_EUI reply (present=%d)", ok ? 1 : 0);
}

ProcessMessage HardwareInventoryModule::handleReceived(const meshtastic_MeshPacket &mp)
{
    // Local-only: ignore anything not addressed directly to this node.
    if (mp.to != nodeDB->getNodeNum())
        return ProcessMessage::CONTINUE;

    if (mp.decoded.payload.size < 1) {
        LOG_WARN("Inventory: empty payload, ignoring");
        return ProcessMessage::STOP;
    }

    uint8_t cmd = mp.decoded.payload.bytes[0];
    switch (cmd) {
    case INVENTORY_CMD_GET_ID:
        sendInventoryID(mp);
        break;
    case INVENTORY_CMD_GET_RADIO_EUI:
        sendRadioEUI(mp);
        break;
    default:
        LOG_WARN("Inventory: unknown command 0x%02x, ignoring", cmd);
        break;
    }

    return ProcessMessage::STOP;
}
