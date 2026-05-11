// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 The Official Mesh Admin

#include "RawSendModule.h"
#include "MeshTypes.h"
#include "NodeDB.h"
#include "PrivatePortnums.h"
#include "RadioInterface.h"
#include "Router.h"
#include "configuration.h"

RawSendModule *rawSendModule;

// Wire-format header length — must equal sizeof(PacketHeader) == MESHTASTIC_HEADER_LENGTH.
static constexpr size_t RAW_HEADER_LEN = MESHTASTIC_HEADER_LENGTH; // 16

// Maximum encrypted body that beginSending() will accept without asserting.
// radioBuffer.payload is MAX_LORA_PAYLOAD_LEN + 1 - sizeof(PacketHeader) = 240 bytes.
static constexpr size_t RAW_BODY_MAX = MAX_LORA_PAYLOAD_LEN + 1 - RAW_HEADER_LEN; // 240

RawSendModule::RawSendModule()
    : SinglePortModule("RawSend", static_cast<meshtastic_PortNum>(PORTNUM_RAW_SEND))
{
    // Only handle packets explicitly addressed to this node; no promiscuous sniffing.
    isPromiscuous = false;
    loopbackOk = false;
}

ProcessMessage RawSendModule::handleReceived(const meshtastic_MeshPacket &mp)
{
    // Ignore packets not addressed directly to us (e.g. broadcasts in transit).
    if (mp.to != nodeDB->getNodeNum()) {
        return ProcessMessage::CONTINUE;
    }

    const uint8_t *buf = mp.decoded.payload.bytes;
    const size_t   len = mp.decoded.payload.size;

    if (len < RAW_HEADER_LEN) {
        LOG_WARN("RawSend: payload too short (%u bytes, need >= %u)", (unsigned)len, (unsigned)RAW_HEADER_LEN);
        return ProcessMessage::STOP;
    }

    const size_t bodyLen = len - RAW_HEADER_LEN;
    if (bodyLen > RAW_BODY_MAX) {
        LOG_WARN("RawSend: body too long (%u bytes, max %u)", (unsigned)bodyLen, (unsigned)RAW_BODY_MAX);
        return ProcessMessage::STOP;
    }

    // Parse the 16-byte on-air header (little-endian fields).
    const uint32_t to       = (uint32_t)buf[0]  | ((uint32_t)buf[1]  << 8) |
                              ((uint32_t)buf[2]  << 16) | ((uint32_t)buf[3]  << 24);
    const uint32_t from     = (uint32_t)buf[4]  | ((uint32_t)buf[5]  << 8) |
                              ((uint32_t)buf[6]  << 16) | ((uint32_t)buf[7]  << 24);
    const uint32_t id       = (uint32_t)buf[8]  | ((uint32_t)buf[9]  << 8) |
                              ((uint32_t)buf[10] << 16) | ((uint32_t)buf[11] << 24);
    const uint8_t  flags    = buf[12];
    const uint8_t  channel  = buf[13];
    const uint8_t  next_hop = buf[14];
    const uint8_t  relay    = buf[15];

    // beginSending() asserts from != 0; catch it early with a clear log message.
    if (from == 0) {
        LOG_WARN("RawSend: from field must be non-zero");
        return ProcessMessage::STOP;
    }

    meshtastic_MeshPacket *txp = packetPool.allocZeroed();
    if (!txp) {
        LOG_ERROR("RawSend: out of packet pool memory");
        return ProcessMessage::STOP;
    }

    txp->to         = to;
    txp->from       = from;
    txp->id         = id;
    txp->channel    = channel;
    txp->next_hop   = next_hop;
    txp->relay_node = relay;
    txp->hop_limit  =  flags & PACKET_FLAGS_HOP_LIMIT_MASK;
    txp->hop_start  = (flags & PACKET_FLAGS_HOP_START_MASK) >> PACKET_FLAGS_HOP_START_SHIFT;
    txp->want_ack   = (flags & PACKET_FLAGS_WANT_ACK_MASK) != 0;
    txp->via_mqtt   = (flags & PACKET_FLAGS_VIA_MQTT_MASK) != 0;

    txp->which_payload_variant = meshtastic_MeshPacket_encrypted_tag;
    if (bodyLen > 0) {
        memcpy(txp->encrypted.bytes, buf + RAW_HEADER_LEN, bodyLen);
    }
    txp->encrypted.size = (pb_size_t)bodyLen;

    LOG_INFO("RawSend: injecting frame to=0x%08x from=0x%08x id=0x%08x bodyLen=%u",
             (unsigned)to, (unsigned)from, (unsigned)id, (unsigned)bodyLen);

    router->rawSend(txp);

    return ProcessMessage::STOP;
}
