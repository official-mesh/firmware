// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 The Official Mesh Admin

#include "PrivacyModeModule.h"
#include "MeshService.h"
#include "NodeDB.h"
#include "PrivatePortnums.h"
#include "Router.h"
#include "configuration.h"
#include "main.h"

PrivacyModeModule *privacyModeModule;

PrivacyModeModule::PrivacyModeModule()
    : SinglePortModule("PrivacyMode", (meshtastic_PortNum)PORTNUM_PRIVACY_MODE)
{
    // Only accept packets addressed directly to this node; do not sniff
    // packets in transit or packets we generated ourselves.
    isPromiscuous = false;
    loopbackOk = false;
}

ProcessMessage PrivacyModeModule::handleReceived(const meshtastic_MeshPacket &mp)
{
    // Only act on packets explicitly addressed to us (not broadcasts).
    if (mp.to != nodeDB->getNodeNum()) {
        return ProcessMessage::CONTINUE;
    }

    if (mp.decoded.payload.size < 1) {
        LOG_WARN("PrivacyMode: empty payload, ignoring");
        return ProcessMessage::STOP;
    }

    uint8_t cmd = mp.decoded.payload.bytes[0];

    switch (cmd) {
    case PRIVACY_CMD_ENABLE:
        if (nodeDB->enablePrivacyMode()) {
            LOG_INFO("PrivacyMode: enabled, rebooting in 3 s");
            rebootAtMsec = millis() + 3000;
        } else {
            LOG_INFO("PrivacyMode: already enabled, no change");
        }
        break;

    case PRIVACY_CMD_DISABLE:
        if (nodeDB->disablePrivacyMode()) {
            LOG_INFO("PrivacyMode: disabled, rebooting in 3 s");
            rebootAtMsec = millis() + 3000;
        } else {
            LOG_INFO("PrivacyMode: already disabled, no change");
        }
        break;

    case PRIVACY_CMD_ROTATE: {
        if (nodeDB->rotatePrivacyIdentity()) {
            NodeNum nodeNum = nodeDB->getNodeNum();
            LOG_INFO("PrivacyMode: identity rotated, new nodeNum=0x%08x", nodeNum);

            // Reply to the phone with new node number + MAC so the Python client can
            // update its cached state immediately (without reconnecting).
            // Format: byte[0] = 0x03, bytes[1-4] = nodeNum (LE), bytes[5-10] = MAC.
            meshtastic_MeshPacket *reply = router->allocForSending();
            if (!reply) {
                LOG_WARN("PrivacyMode: packet pool exhausted, rotate reply dropped");
                break;
            }
            reply->decoded.portnum = (meshtastic_PortNum)PORTNUM_PRIVACY_MODE;
            reply->decoded.request_id = mp.id;
            reply->to = getFrom(&mp); // back to phone (from=0 for local packets)
            reply->decoded.payload.bytes[0] = PRIVACY_CMD_ROTATE;
            reply->decoded.payload.bytes[1] = (nodeNum >> 0) & 0xff;
            reply->decoded.payload.bytes[2] = (nodeNum >> 8) & 0xff;
            reply->decoded.payload.bytes[3] = (nodeNum >> 16) & 0xff;
            reply->decoded.payload.bytes[4] = (nodeNum >> 24) & 0xff;
            memcpy(&reply->decoded.payload.bytes[5], owner.macaddr, 6);
            reply->decoded.payload.bytes[11] = (uint8_t)owner.hw_model;
            reply->decoded.payload.size = 12;
            service->sendToPhone(reply);
        } else {
            LOG_WARN("PrivacyMode: rotation failed — privacy mode not active?");
        }
        break;
    }

    case PRIVACY_CMD_STATUS: {
        bool enabled = nodeDB->isPrivacyModeEnabled();
        NodeNum nodeNum = nodeDB->getNodeNum();

        meshtastic_MeshPacket *reply = router->allocForSending();
        if (!reply) {
            LOG_WARN("PrivacyMode: packet pool exhausted, status reply dropped");
            break;
        }
        reply->decoded.portnum = (meshtastic_PortNum)PORTNUM_PRIVACY_MODE;
        reply->decoded.request_id = mp.id;
        reply->to = getFrom(&mp); // back to whoever asked (0 = phone)
        reply->decoded.payload.bytes[0] = enabled ? 1 : 0;
        reply->decoded.payload.bytes[1] = (nodeNum >> 0) & 0xff;
        reply->decoded.payload.bytes[2] = (nodeNum >> 8) & 0xff;
        reply->decoded.payload.bytes[3] = (nodeNum >> 16) & 0xff;
        reply->decoded.payload.bytes[4] = (nodeNum >> 24) & 0xff;
        memcpy(&reply->decoded.payload.bytes[5], owner.macaddr, 6);
        reply->decoded.payload.bytes[11] = (uint8_t)owner.hw_model;
        reply->decoded.payload.size = 12;

        LOG_INFO("PrivacyMode: status query — enabled=%d nodeNum=0x%08x hw_model=%u", enabled, nodeNum, (unsigned)owner.hw_model);
        service->sendToPhone(reply);
        break;
    }

    case PRIVACY_CMD_SET_IDENTITY: {
        // Payload: byte[0]=cmd, bytes[1-4]=nodeNum (LE), bytes[5-36]=privKey, bytes[37-68]=pubKey,
        //          byte[69]=hwModel, bytes[70-109]=long_name, bytes[110-114]=short_name,
        //          bytes[115-120]=MAC (optional; absent or all-zero → auto-generate)
        if (mp.decoded.payload.size < 115) {
            LOG_WARN("PrivacyMode: SET_IDENTITY payload too short (%u < 115), ignoring", mp.decoded.payload.size);
            break;
        }
        const uint8_t *b = mp.decoded.payload.bytes;
        NodeNum requestedNum = (uint32_t)b[1] | ((uint32_t)b[2] << 8) | ((uint32_t)b[3] << 16) | ((uint32_t)b[4] << 24);
        const uint8_t *privKey = b + 5;
        const uint8_t *pubKey  = b + 37;
        uint8_t hwModel        = b[69];
        // Null-terminate defensively before passing as C strings
        char longName[40];
        char shortName[5];
        memcpy(longName,  b + 70,  sizeof(longName));  longName[sizeof(longName) - 1]   = '\0';
        memcpy(shortName, b + 110, sizeof(shortName)); shortName[sizeof(shortName) - 1] = '\0';
        // MAC field is optional (6 bytes at offset 115); nullptr means auto-generate.
        const uint8_t *macAddr = (mp.decoded.payload.size >= 121) ? (b + 115) : nullptr;

        if (nodeDB->rotatePrivacyIdentity(requestedNum, privKey, pubKey, hwModel, longName, shortName, macAddr)) {
            NodeNum nodeNum = nodeDB->getNodeNum();
            LOG_INFO("PrivacyMode: identity set, nodeNum=0x%08x", nodeNum);

            meshtastic_MeshPacket *reply = router->allocForSending();
            if (!reply) {
                LOG_WARN("PrivacyMode: packet pool exhausted, SET_IDENTITY reply dropped");
                break;
            }
            reply->decoded.portnum = (meshtastic_PortNum)PORTNUM_PRIVACY_MODE;
            reply->decoded.request_id = mp.id;
            reply->to = getFrom(&mp);
            reply->decoded.payload.bytes[0] = PRIVACY_CMD_SET_IDENTITY;
            reply->decoded.payload.bytes[1] = (nodeNum >> 0)  & 0xff;
            reply->decoded.payload.bytes[2] = (nodeNum >> 8)  & 0xff;
            reply->decoded.payload.bytes[3] = (nodeNum >> 16) & 0xff;
            reply->decoded.payload.bytes[4] = (nodeNum >> 24) & 0xff;
            memcpy(&reply->decoded.payload.bytes[5], owner.macaddr, 6);
            reply->decoded.payload.bytes[11] = (uint8_t)owner.hw_model;
            reply->decoded.payload.size = 12;
            service->sendToPhone(reply);
        } else {
            LOG_WARN("PrivacyMode: SET_IDENTITY failed — privacy mode not active or invalid node num");
        }
        break;
    }

    case PRIVACY_CMD_SET_HOP_WEIGHTS: {
        if (mp.decoded.payload.size < 5) {
            LOG_WARN("PrivacyMode: SET_HOP_WEIGHTS payload too short (%u < 5), ignoring", mp.decoded.payload.size);
            break;
        }
        const uint8_t *b = mp.decoded.payload.bytes;
        uint8_t weights[4] = {b[1], b[2], b[3], b[4]};
        if ((weights[0] | weights[1] | weights[2] | weights[3]) == 0) {
            LOG_WARN("PrivacyMode: SET_HOP_WEIGHTS all-zero rejected");
            break;
        }
        nodeDB->setPrivacyHopWeights(weights);
        LOG_INFO("PrivacyMode: hop weights set to [%u, %u, %u, %u]", weights[0], weights[1], weights[2], weights[3]);
        break;
    }

    case PRIVACY_CMD_SET_RELAY_ATTRIBUTION_WINDOW: {
        if (mp.decoded.payload.size < 3) {
            LOG_WARN("PrivacyMode: SET_RELAY_ATTRIBUTION_WINDOW payload too short (%u < 3), ignoring", mp.decoded.payload.size);
            break;
        }
        const uint8_t *b = mp.decoded.payload.bytes;
        uint16_t secs = (uint16_t)b[1] | ((uint16_t)b[2] << 8);
        nodeDB->setRelayAttributionWindowSecs(secs);
        uint16_t applied = nodeDB->getRelayAttributionWindowSecs();
        LOG_INFO("PrivacyMode: relay-attribution window set to %u s", (unsigned)applied);

        meshtastic_MeshPacket *reply = router->allocForSending();
        if (!reply) {
            LOG_WARN("PrivacyMode: packet pool exhausted, SET_RELAY_ATTRIBUTION_WINDOW reply dropped");
            break;
        }
        reply->decoded.portnum = (meshtastic_PortNum)PORTNUM_PRIVACY_MODE;
        reply->decoded.request_id = mp.id;
        reply->to = getFrom(&mp);
        reply->decoded.payload.bytes[0] = PRIVACY_CMD_SET_RELAY_ATTRIBUTION_WINDOW;
        reply->decoded.payload.bytes[1] = (uint8_t)(applied & 0xff);
        reply->decoded.payload.bytes[2] = (uint8_t)((applied >> 8) & 0xff);
        reply->decoded.payload.size = 3;
        service->sendToPhone(reply);
        break;
    }

    default:
        LOG_WARN("PrivacyMode: unknown command 0x%02x, ignoring", cmd);
        break;
    }

    return ProcessMessage::STOP;
}
