// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 The Official Mesh Admin

#include "CapabilitiesModule.h"
#include "MeshService.h"
#include "NodeDB.h"
#include "PrivatePortnums.h"
#include "Router.h"
#include "configuration.h"

CapabilitiesModule *capabilitiesModule;

CapabilitiesModule::CapabilitiesModule()
    : SinglePortModule("Capabilities", (meshtastic_PortNum)PORTNUM_CAPABILITIES)
{
    isPromiscuous = false;
    loopbackOk = false;
}

// Build the capability bitmap at compile time.  Always-set features (every
// module this fork ships unconditionally) are not in the bitmap — clients
// connected to a build of this fork can assume their presence.  Only
// build-conditional features take a bit.  If any conditional rule changes
// in Modules.cpp / a HAS_* flag, mirror it here or the bitmap will lie.
static uint16_t buildCapabilityBitmap()
{
    uint16_t bits = 0;
#ifdef ARCH_ESP32
    bits |= CAP_BIT_MULTI_WIFI;
#endif
#if HAS_WIREGUARD
    bits |= CAP_BIT_WIREGUARD_CONTROL;
#endif
    // Sub-capability of HardwareInventory: GET_RADIO_EUI returns a value only
    // when the build wires up an LR11x0-family radio (LR1110 / LR1120 / LR1121).
#if defined(USE_LR1110) || defined(USE_LR1120) || defined(USE_LR1121)
    bits |= CAP_BIT_RADIO_EUI;
#endif
#if HAS_REPLAY_COUNTER
    bits |= CAP_BIT_REPLAY_COUNTER;
#endif
#if HAS_RAW_RECV_SCAN
    bits |= CAP_BIT_RAW_RECV_SCAN;
#endif
#if defined(MDB_DUALBOOT) && defined(MDB_NET_OTA_HEADLESS)
    bits |= CAP_BIT_DUALBOOT_NET_OTA;
#endif
    return bits;
}

void CapabilitiesModule::sendCapabilities(const meshtastic_MeshPacket &mp)
{
    meshtastic_MeshPacket *reply = router->allocForSending();
    if (!reply) {
        LOG_WARN("Capabilities: packet pool exhausted, query reply dropped");
        return;
    }
    reply->decoded.portnum = (meshtastic_PortNum)PORTNUM_CAPABILITIES;
    reply->decoded.request_id = mp.id;
    reply->to = getFrom(&mp);

    const uint16_t cap = buildCapabilityBitmap();
    reply->decoded.payload.bytes[0] = CAPABILITIES_CMD_QUERY;
    reply->decoded.payload.bytes[1] = PRIVATE_PROTO_VERSION;
    reply->decoded.payload.bytes[2] = (uint8_t)(cap & 0xff);
    reply->decoded.payload.bytes[3] = (uint8_t)((cap >> 8) & 0xff);
    reply->decoded.payload.size = 4;

    service->sendToPhone(reply);
    LOG_INFO("Capabilities: QUERY reply cap=0x%04x version=%d", cap, PRIVATE_PROTO_VERSION);
}

ProcessMessage CapabilitiesModule::handleReceived(const meshtastic_MeshPacket &mp)
{
    // Addressed-to-me only; this module produces no airtime unless queried.
    if (mp.to != nodeDB->getNodeNum())
        return ProcessMessage::CONTINUE;

    if (mp.decoded.payload.size < 1) {
        LOG_WARN("Capabilities: empty payload, ignoring");
        return ProcessMessage::STOP;
    }

    uint8_t cmd = mp.decoded.payload.bytes[0];
    switch (cmd) {
    case CAPABILITIES_CMD_QUERY:
        sendCapabilities(mp);
        break;
    default:
        LOG_WARN("Capabilities: unknown command 0x%02x, ignoring", cmd);
        break;
    }

    return ProcessMessage::STOP;
}
