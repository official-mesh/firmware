// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 The Official Mesh Admin

#include "PriorityTxModule.h"
#include "MeshService.h"
#include "MeshTypes.h"
#include "NodeDB.h"
#include "PrivatePortnums.h"
#include "RadioLibInterface.h"
#include "Router.h"
#include "configuration.h"
#include "mesh/RadioInterface.h"

PriorityTxModule *priorityTxModule;

PriorityTxModule::PriorityTxModule()
    : SinglePortModule("PriorityTx", static_cast<meshtastic_PortNum>(PORTNUM_PRIORITY_TX))
{
    isPromiscuous = false;
    loopbackOk = false;
}

void PriorityTxModule::handleBlast(const meshtastic_MeshPacket &mp)
{
    const uint8_t *buf = mp.decoded.payload.bytes;
    const size_t total = mp.decoded.payload.size;

    bool ok = false;
    uint8_t errCode = 0;
    uint8_t framesSent = 0;
    uint32_t airtimeMs = 0;
    uint8_t requestedRepeats = 0;

    if (total < PRIORITYTX_OPTIONS_LEN + PRIORITYTX_HEADER_LEN) {
        LOG_WARN("PriorityTx: payload too short (%u, need >= %u)", (unsigned)total,
                 (unsigned)(PRIORITYTX_OPTIONS_LEN + PRIORITYTX_HEADER_LEN));
        errCode = 1;
    } else {
        // Options block.
        requestedRepeats = buf[1];
        const uint8_t repeats = (requestedRepeats == 0) ? 1 : requestedRepeats;
        const uint16_t jitterMs = (uint16_t)buf[2] | ((uint16_t)buf[3] << 8);
        const uint16_t preamble = (uint16_t)buf[4] | ((uint16_t)buf[5] << 8);
        const int8_t powerDbm = (int8_t)buf[6];
        const uint8_t flags = buf[7];

        // 16-byte on-air header (same layout as RawSendModule).
        const uint8_t *hdr = &buf[PRIORITYTX_OPTIONS_LEN];
        const size_t bodyLen = total - PRIORITYTX_OPTIONS_LEN - PRIORITYTX_HEADER_LEN;
        if (bodyLen > PRIORITYTX_BODY_MAX) {
            LOG_WARN("PriorityTx: body too long (%u, max %u)", (unsigned)bodyLen, (unsigned)PRIORITYTX_BODY_MAX);
            errCode = 2;
        } else {
            const uint32_t to = (uint32_t)hdr[0] | ((uint32_t)hdr[1] << 8) | ((uint32_t)hdr[2] << 16) | ((uint32_t)hdr[3] << 24);
            const uint32_t from = (uint32_t)hdr[4] | ((uint32_t)hdr[5] << 8) | ((uint32_t)hdr[6] << 16) | ((uint32_t)hdr[7] << 24);
            const uint32_t id = (uint32_t)hdr[8] | ((uint32_t)hdr[9] << 8) | ((uint32_t)hdr[10] << 16) | ((uint32_t)hdr[11] << 24);
            const uint8_t flagsByte = hdr[12];
            const uint8_t channel = hdr[13];
            const uint8_t nextHop = hdr[14];
            const uint8_t relay = hdr[15];

            if (from == 0) {
                LOG_WARN("PriorityTx: from must be non-zero");
                errCode = 3;
            } else if (RadioLibInterface::instance == nullptr) {
                errCode = 4;
            } else {
                meshtastic_MeshPacket *txp = packetPool.allocZeroed();
                if (!txp) {
                    LOG_ERROR("PriorityTx: out of packet pool memory");
                    errCode = 5;
                } else {
                    txp->to = to;
                    txp->from = from;
                    txp->id = id;
                    txp->channel = channel;
                    txp->next_hop = nextHop;
                    txp->relay_node = relay;
                    txp->hop_limit = flagsByte & PACKET_FLAGS_HOP_LIMIT_MASK;
                    txp->hop_start = (flagsByte & PACKET_FLAGS_HOP_START_MASK) >> PACKET_FLAGS_HOP_START_SHIFT;
                    txp->want_ack = (flagsByte & PACKET_FLAGS_WANT_ACK_MASK) != 0;
                    txp->via_mqtt = (flagsByte & PACKET_FLAGS_VIA_MQTT_MASK) != 0;

                    txp->which_payload_variant = meshtastic_MeshPacket_encrypted_tag;
                    if (bodyLen > 0)
                        memcpy(txp->encrypted.bytes, &buf[PRIORITYTX_OPTIONS_LEN + PRIORITYTX_HEADER_LEN], bodyLen);
                    txp->encrypted.size = (pb_size_t)bodyLen;

                    LOG_INFO("PriorityTx: BLAST to=0x%08x from=0x%08x repeats=%u jitter=%ums preamble=%u power=%d flags=0x%02x",
                             (unsigned)to, (unsigned)from, (unsigned)repeats, (unsigned)jitterMs, (unsigned)preamble,
                             (int)powerDbm, (unsigned)flags);

                    ok = RadioLibInterface::instance->priorityTransmit(txp, repeats, jitterMs, preamble, powerDbm, flags,
                                                                       &framesSent, &airtimeMs);
                    if (!ok)
                        errCode = (flags & PRIORITYTX_FLAG_RESPECT_CAD) ? 7 : 6;

                    packetPool.release(txp);
                }
            }
        }
    }

    meshtastic_MeshPacket *reply = router->allocForSending();
    if (!reply) {
        LOG_WARN("PriorityTx: packet pool exhausted, BLAST reply dropped");
        return;
    }
    reply->decoded.portnum = static_cast<meshtastic_PortNum>(PORTNUM_PRIORITY_TX);
    reply->decoded.request_id = mp.id;
    reply->to = getFrom(&mp);
    reply->decoded.payload.bytes[0] = PRIORITYTX_CMD_BLAST;
    reply->decoded.payload.bytes[1] = ok ? 1 : 0;
    reply->decoded.payload.bytes[2] = errCode;
    reply->decoded.payload.bytes[3] = framesSent;
    reply->decoded.payload.bytes[4] = (uint8_t)(airtimeMs & 0xff);
    reply->decoded.payload.bytes[5] = (uint8_t)((airtimeMs >> 8) & 0xff);
    reply->decoded.payload.bytes[6] = (uint8_t)((airtimeMs >> 16) & 0xff);
    reply->decoded.payload.bytes[7] = (uint8_t)((airtimeMs >> 24) & 0xff);
    reply->decoded.payload.bytes[8] = requestedRepeats;
    reply->decoded.payload.size = 9;
    service->sendToPhone(reply);
}

ProcessMessage PriorityTxModule::handleReceived(const meshtastic_MeshPacket &mp)
{
    if (mp.to != nodeDB->getNodeNum())
        return ProcessMessage::CONTINUE;

    if (mp.decoded.payload.size < 1) {
        LOG_WARN("PriorityTx: empty payload, ignoring");
        return ProcessMessage::STOP;
    }

    uint8_t cmd = mp.decoded.payload.bytes[0];
    switch (cmd) {
    case PRIORITYTX_CMD_BLAST:
        handleBlast(mp);
        break;
    default:
        LOG_WARN("PriorityTx: unknown command 0x%02x, ignoring", cmd);
        break;
    }

    return ProcessMessage::STOP;
}
