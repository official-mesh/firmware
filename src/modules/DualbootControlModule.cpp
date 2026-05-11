// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 The Official Mesh Admin

#include "configuration.h"

#if defined(MDB_DUALBOOT) && defined(MDB_NET_OTA_HEADLESS)

#include "DualbootControlModule.h"
#include "MeshService.h"
#include "NodeDB.h"
#include "PrivatePortnums.h"
#include "Router.h"
#include "main.h"
#include "platform/esp32/MeshDualbootHook.h"

#include <stdio.h>
#include <string.h>

DualbootControlModule *dualbootControlModule;

DualbootControlModule::DualbootControlModule()
    : SinglePortModule("DualbootControl", (meshtastic_PortNum)PORTNUM_DUALBOOT_CONTROL)
{
    isPromiscuous = false;
    loopbackOk = false;
}

static meshtastic_MeshPacket *allocReplyTo(const meshtastic_MeshPacket &mp)
{
    meshtastic_MeshPacket *r = router->allocForSending();
    if (!r)
        return nullptr;
    r->decoded.portnum = (meshtastic_PortNum)PORTNUM_DUALBOOT_CONTROL;
    r->decoded.request_id = mp.id;
    r->to = getFrom(&mp);
    return r;
}

static void sendStatusReply(const meshtastic_MeshPacket &mp, uint8_t reply_cmd, uint8_t status)
{
    meshtastic_MeshPacket *reply = allocReplyTo(mp);
    if (!reply) {
        LOG_WARN("Dualboot: packet pool exhausted (status reply)");
        return;
    }
    reply->decoded.payload.bytes[0] = reply_cmd;
    reply->decoded.payload.bytes[1] = status;
    reply->decoded.payload.size = 2;
    service->sendToPhone(reply);
}

// True iff the packet came from a locally-attached operator (USB serial /
// BLE / TCP phone API), not over the LoRa mesh or an MQTT bridge. Used to
// gate net-OTA control commands: an attacker who can mesh-trigger a victim
// into joining their AP defeats the bin-level HMAC scheme (because the
// HMAC key is the same PSK they chose), so the trigger has to be pinned
// to "operator with physical or proximity access."
//
// Mirrors the (rx_snr == 0 && rx_rssi == 0) sentinel that RadioLibInterface
// already uses to distinguish locally-generated from radio-received packets:
// the radio chip's noise-floor offset guarantees it never produces exactly
// (0, 0) for a real LoRa receive (see RadioLibInterface.cpp). `via_mqtt`
// covers the MQTT-bridged path. `from == ourNodeNum` is defense in depth
// only — `from` is spoofable over the air, so it is not load-bearing on
// its own; the rssi/snr/mqtt triple is what actually pins transport.
static bool fromLocalTransport(const meshtastic_MeshPacket &mp)
{
    return (mp.from == nodeDB->getNodeNum())
        && (mp.rx_rssi == 0)
        && (mp.rx_snr == 0)
        && (!mp.via_mqtt);
}

// Parse one length-prefixed UTF-8 string at the head of `body`: a `len` byte
// followed by `len` bytes of content. Writes a NUL-terminated copy to `out`
// and returns the number of bytes consumed (1 + len). Returns 0 on any
// length-violation: missing prefix, truncated content, or content + NUL
// would overflow `out_cap`.
static size_t parseLenStr(const uint8_t *body, size_t body_len, char *out, size_t out_cap)
{
    if (body_len < 1)
        return 0;
    const uint8_t len = body[0];
    if ((size_t)1 + len > body_len)
        return 0;
    if ((size_t)len + 1 > out_cap)
        return 0;
    memcpy(out, body + 1, len);
    out[len] = '\0';
    return (size_t)1 + len;
}

ProcessMessage DualbootControlModule::handleReceived(const meshtastic_MeshPacket &mp)
{
    if (mp.to != nodeDB->getNodeNum())
        return ProcessMessage::CONTINUE;

    if (mp.decoded.payload.size < 1) {
        LOG_WARN("Dualboot: empty payload, ignoring");
        return ProcessMessage::STOP;
    }

    const uint8_t cmd = mp.decoded.payload.bytes[0];

    if (!fromLocalTransport(mp)) {
        LOG_WARN("Dualboot: rejecting cmd 0x%02x via untrusted transport (rssi=%d snr=%.1f mqtt=%d from=0x%x)",
                 cmd, (int)mp.rx_rssi, (double)mp.rx_snr, (int)mp.via_mqtt, (unsigned)mp.from);
        const uint8_t reply_cmd = (cmd == MDB_CTRL_CMD_REQUEST_NET_FLASH)
                                      ? MDB_CTRL_RPLY_REQUEST_NET_FLASH
                                      : MDB_CTRL_RPLY_SET_WIFI;
        sendStatusReply(mp, reply_cmd, MDB_CTRL_STATUS_FORBIDDEN_VIA_MESH);
        return ProcessMessage::STOP;
    }

    const uint8_t *body = mp.decoded.payload.bytes + 1;
    const size_t body_len = mp.decoded.payload.size - 1;

    // 802.11 caps: SSID 32 bytes, WPA2 passphrase 8–63 bytes, WPA2-PSK hex 64
    // chars (= 32 raw bytes, transmitted as 64 ASCII bytes). +1 for NUL.
    char ssid[33];
    char psk[65];

    switch (cmd) {

    case MDB_CTRL_CMD_SET_WIFI: {
        size_t n = parseLenStr(body, body_len, ssid, sizeof(ssid));
        if (n == 0 || ssid[0] == '\0') {
            sendStatusReply(mp, MDB_CTRL_RPLY_SET_WIFI, MDB_CTRL_STATUS_BAD_REQUEST);
            break;
        }
        size_t m = parseLenStr(body + n, body_len - n, psk, sizeof(psk));
        if (m == 0) {
            sendStatusReply(mp, MDB_CTRL_RPLY_SET_WIFI, MDB_CTRL_STATUS_BAD_REQUEST);
            break;
        }
        LOG_INFO("Dualboot: SET_WIFI ssid=\"%s\"", ssid);
        const bool ok = mdb::set_net_flash_wifi(ssid, psk);
        sendStatusReply(mp, MDB_CTRL_RPLY_SET_WIFI,
                        ok ? MDB_CTRL_STATUS_OK : MDB_CTRL_STATUS_NVS_WRITE_FAILED);
        break;
    }

    case MDB_CTRL_CMD_REQUEST_NET_FLASH: {
        size_t n = parseLenStr(body, body_len, ssid, sizeof(ssid));
        if (n == 0 || ssid[0] == '\0') {
            sendStatusReply(mp, MDB_CTRL_RPLY_REQUEST_NET_FLASH, MDB_CTRL_STATUS_BAD_REQUEST);
            break;
        }
        size_t m = parseLenStr(body + n, body_len - n, psk, sizeof(psk));
        if (m == 0 || body_len - n - m < 2) {
            sendStatusReply(mp, MDB_CTRL_RPLY_REQUEST_NET_FLASH, MDB_CTRL_STATUS_BAD_REQUEST);
            break;
        }
        const uint8_t *t = body + n + m;
        const uint16_t timeout_s = (uint16_t)t[0] | ((uint16_t)t[1] << 8);

        LOG_INFO("Dualboot: REQUEST_NET_FLASH ssid=\"%s\" timeout=%us", ssid, (unsigned)timeout_s);

        // request_net_flash() does not return on success — it persists nf_pending
        // and reboots into the selector. If it does return, the NVS write failed.
        (void)mdb::request_net_flash(ssid, psk, timeout_s);
        sendStatusReply(mp, MDB_CTRL_RPLY_REQUEST_NET_FLASH, MDB_CTRL_STATUS_NVS_WRITE_FAILED);
        break;
    }

    default:
        LOG_WARN("Dualboot: unknown cmd 0x%02x", cmd);
        break;
    }

    return ProcessMessage::STOP;
}

#endif // MDB_DUALBOOT && MDB_NET_OTA_HEADLESS
