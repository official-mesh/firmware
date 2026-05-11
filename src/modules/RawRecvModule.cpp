// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 The Official Mesh Admin

#include "RawRecvModule.h"
#include "MeshService.h"
#include "NodeDB.h"
#include "PrivatePortnums.h"
#include "RadioInterface.h"
#include "RadioLibInterface.h"
#include "Router.h"
#include "configuration.h"
#include "mesh/Channels.h"
#include "mesh/generated/meshtastic/mesh.pb.h"
#include <stdint.h>

RawRecvModule *rawRecvModule;
RawRecvControlModule *rawRecvControlModule;

static bool g_rawRecvEnabled = false;
static bool g_rawRecvLoaded  = false;

static uint32_t g_rawRecvDroppedSendToPhone = 0;

bool rawRecvIsEnabled()
{
    if (!g_rawRecvLoaded && nodeDB) {
        g_rawRecvEnabled = nodeDB->isRawRecvEnabled();
        g_rawRecvLoaded  = true;
    }
    return g_rawRecvEnabled;
}

void rawRecvSetEnabled(bool enabled)
{
    g_rawRecvEnabled = enabled;
    g_rawRecvLoaded  = true;
    if (nodeDB) {
        nodeDB->setRawRecvEnabled(enabled);
    }
}

// Pack a MeshPacket's per-hop / header fields back into the 8-bit on-air flags byte.
static uint8_t packOnAirFlags(const meshtastic_MeshPacket &mp)
{
    uint8_t f = 0;
    f |= (uint8_t)(mp.hop_limit & PACKET_FLAGS_HOP_LIMIT_MASK);
    if (mp.want_ack) f |= PACKET_FLAGS_WANT_ACK_MASK;
    if (mp.via_mqtt) f |= PACKET_FLAGS_VIA_MQTT_MASK;
    f |= (uint8_t)((mp.hop_start << PACKET_FLAGS_HOP_START_SHIFT) & PACKET_FLAGS_HOP_START_MASK);
    return f;
}

static void writeU32LE(uint8_t *buf, uint32_t v)
{
    buf[0] = (uint8_t)(v & 0xff);
    buf[1] = (uint8_t)((v >> 8)  & 0xff);
    buf[2] = (uint8_t)((v >> 16) & 0xff);
    buf[3] = (uint8_t)((v >> 24) & 0xff);
}

static void writeU16LE(uint8_t *buf, uint16_t v)
{
    buf[0] = (uint8_t)(v & 0xff);
    buf[1] = (uint8_t)((v >> 8) & 0xff);
}

static void writeI32LE(uint8_t *buf, int32_t v)
{
    writeU32LE(buf, (uint32_t)v);
}

// Clamp a float to int8 range.
static int8_t clampI8(float v)
{
    if (v >  127.0f) return  127;
    if (v < -128.0f) return -128;
    return (int8_t)v;
}

RawRecvModule::RawRecvModule() : MeshModule("RawRecv")
{
    // Hear every packet regardless of addressing or decryption.
    isPromiscuous = true;
    encryptedOk   = true;
    loopbackOk    = false;
}

bool RawRecvModule::wantPacket(const meshtastic_MeshPacket *p)
{
    if (!rawRecvIsEnabled()) return false;
    if (!p) return false;
    // Don't observe our own locally-generated traffic or the control-port
    // reply that RawRecvControlModule is about to send to the phone.
    if (p->from == 0) return false;
    if (nodeDB && (p->from == nodeDB->getNodeNum() || nodeDB->wasRecentlyUs(p->from))) return false;
    return true;
}

ProcessMessage RawRecvModule::handleReceived(const meshtastic_MeshPacket &mp)
{
    // Defensive: wantPacket() should have already filtered, but guard anyway
    // so an enable flip mid-dispatch can't slip a packet through.
    if (!rawRecvIsEnabled()) return ProcessMessage::CONTINUE;

    const size_t maxBody = sizeof(((meshtastic_Data *)nullptr)->payload.bytes) - RAW_RECV_OBS_HEADER_LEN;

    uint8_t obsFlags = 0;
    uint8_t bodyBuf[sizeof(((meshtastic_Data *)nullptr)->payload.bytes)];
    size_t  bodyLen  = 0;

    if (mp.which_payload_variant == meshtastic_MeshPacket_decoded_tag) {
        // Firmware already decrypted.  Re-encode the Data protobuf so meshbot
        // can parse it without needing the key; flag it as plaintext.
        obsFlags |= RAW_RECV_OBS_FLAG_BODY_PLAINTEXT | RAW_RECV_OBS_FLAG_DECODE_OK;
        bodyLen = pb_encode_to_bytes(bodyBuf, sizeof(bodyBuf), &meshtastic_Data_msg, &mp.decoded);
    } else if (mp.which_payload_variant == meshtastic_MeshPacket_encrypted_tag) {
        size_t n = mp.encrypted.size;
        if (n > sizeof(bodyBuf)) n = sizeof(bodyBuf);
        if (n > 0) memcpy(bodyBuf, mp.encrypted.bytes, n);
        bodyLen = n;
    } else {
        // Unknown variant — nothing useful to forward.
        return ProcessMessage::CONTINUE;
    }

    if (mp.pki_encrypted) obsFlags |= RAW_RECV_OBS_FLAG_PKI_ENCRYPTED;

    if (bodyLen > maxBody) {
        // Truncate rather than drop: the header metadata is still useful
        // and this only happens for corrupt / over-long frames. Logged
        // because the v2 header eats 17 more bytes than v1 — anything
        // built against the old 201-byte body cap may now hit this.
        LOG_WARN("RawRecv: body truncated %u→%u (id=0x%08x from=0x%08x)",
                 (unsigned)bodyLen, (unsigned)maxBody, mp.id, mp.from);
        bodyLen = maxBody;
    }

    meshtastic_MeshPacket *obs = router ? router->allocForSending() : nullptr;
    if (!obs) {
        // Out of packet pool — count and move on; next observation will retry.
        g_rawRecvDroppedSendToPhone++;
        return ProcessMessage::CONTINUE;
    }

    obs->to                    = nodeDB ? nodeDB->getNodeNum() : 0;
    obs->from                  = obs->to;
    obs->hop_limit             = 0;
    obs->hop_start             = 0;
    obs->want_ack              = false;
    obs->via_mqtt              = false;
    obs->which_payload_variant = meshtastic_MeshPacket_decoded_tag;
    obs->decoded.portnum       = (meshtastic_PortNum)PORTNUM_RAW_RECV;

    // Resolve per-packet RF metadata captured during addReceiveMetadata.
    // Lookup may fail if the ring rolled over before this observation
    // reached us — in that case ext_flags stays cleared.
    RadioInterface::RxRfMeta rfMeta = {};
    bool haveRfMeta = false;
    if (RadioLibInterface::instance) {
        haveRfMeta = RadioLibInterface::instance->lookupRxRfMeta(mp.from, mp.id, &rfMeta);
    }

    // Modem config is constant per channel; treat as always-valid when sf
    // is plausible (5..12 covers SX126x/LR11x0; SX127x is the same range).
    uint8_t  modemSf = 0;
    uint32_t modemBwHz = 0;
    uint8_t  modemCr = 0;
    uint32_t modemFreqHz = 0;
    uint16_t modemPreambleLen = 0;
    if (RadioLibInterface::instance) {
        RadioLibInterface::instance->getModemConfig(&modemSf, &modemBwHz, &modemCr, &modemFreqHz, &modemPreambleLen);
    }
    // Require freq_hz to be set too — savedFreq starts at 0.0f and is only
    // populated after applyModemConfig() runs, so a packet observed before
    // the radio is fully configured would otherwise advertise freq_hz=0
    // with the validity bit set.
    const bool modemConfigValid = (modemSf >= 5 && modemSf <= 12 && modemFreqHz != 0);

    uint16_t extFlags = 0;
    if (haveRfMeta && rfMeta.cfoValid)        extFlags |= RAW_RECV_OBS_EXT_CFO_VALID;
    if (modemConfigValid)                     extFlags |= RAW_RECV_OBS_EXT_MODEM_CONFIG_VALID;
    if (modemPreambleLen > 0)                 extFlags |= RAW_RECV_OBS_EXT_PREAMBLE_VALID;
    if (haveRfMeta && rfMeta.noiseFloorValid) extFlags |= RAW_RECV_OBS_EXT_NOISE_FLOOR_VALID;

    uint8_t *p = obs->decoded.payload.bytes;
    p[0] = RAW_RECV_OBS_VERSION;
    p[1] = obsFlags;
    writeU32LE(&p[2],  mp.from);
    writeU32LE(&p[6],  mp.to);
    writeU32LE(&p[10], mp.id);
    p[14] = packOnAirFlags(mp);
    // Router::perhapsDecode overwrites mp.channel with the channel index
    // (0–7) on a successful decode, discarding the on-air hash that we want
    // to forward.  Resolve the index back to its hash when the packet is
    // already decoded; for undecoded packets mp.channel IS the on-air hash.
    uint8_t channel_hash_byte = mp.channel;
    if (mp.which_payload_variant == meshtastic_MeshPacket_decoded_tag) {
        int16_t h = channels.getHash((ChannelIndex)mp.channel);
        if (h >= 0) channel_hash_byte = (uint8_t)h;
    }
    p[15] = channel_hash_byte;
    p[16] = mp.next_hop;
    p[17] = mp.relay_node;
    p[18] = (uint8_t)clampI8(mp.rx_snr * 4.0f);
    p[19] = (uint8_t)clampI8((float)mp.rx_rssi);
    writeU32LE(&p[20], mp.rx_time);
    writeU32LE(&p[24], (uint32_t)millis());
    writeU16LE(&p[28], (uint16_t)bodyLen);
    // v2 tail starts at byte 30.
    writeU16LE(&p[30], extFlags);
    writeI32LE(&p[32], (extFlags & RAW_RECV_OBS_EXT_CFO_VALID) ? rfMeta.cfoHz : 0);
    p[36] = (extFlags & RAW_RECV_OBS_EXT_MODEM_CONFIG_VALID) ? modemSf : 0;
    writeU32LE(&p[37], (extFlags & RAW_RECV_OBS_EXT_MODEM_CONFIG_VALID) ? modemBwHz : 0);
    p[41] = (extFlags & RAW_RECV_OBS_EXT_MODEM_CONFIG_VALID) ? modemCr : 0;
    writeU32LE(&p[42], (extFlags & RAW_RECV_OBS_EXT_MODEM_CONFIG_VALID) ? modemFreqHz : 0);
    writeU16LE(&p[46], (extFlags & RAW_RECV_OBS_EXT_PREAMBLE_VALID) ? modemPreambleLen : 0);
    p[48] = (uint8_t)((extFlags & RAW_RECV_OBS_EXT_NOISE_FLOOR_VALID) ? rfMeta.noiseFloorDbm : INT8_MIN);
    if (bodyLen > 0) memcpy(&p[RAW_RECV_OBS_HEADER_LEN], bodyBuf, bodyLen);
    obs->decoded.payload.size = (pb_size_t)(RAW_RECV_OBS_HEADER_LEN + bodyLen);

    if (service) {
        service->sendToPhone(obs);
    } else {
        packetPool.release(obs);
    }

    return ProcessMessage::CONTINUE;
}

// ── Control port ────────────────────────────────────────────────────────────

#if HAS_RAW_RECV_SCAN
#include "BlackoutModule.h"
#include "RadioLibInterface.h"
#endif

RawRecvControlModule::RawRecvControlModule()
    : SinglePortModule("RawRecvCtl", static_cast<meshtastic_PortNum>(PORTNUM_RAW_RECV))
#if HAS_RAW_RECV_SCAN
    , concurrency::OSThread("RawRecvScan")
#endif
{
    isPromiscuous = false;
    loopbackOk    = false;
#if HAS_RAW_RECV_SCAN
    // Scan thread is idle until the SCAN opcode arrives — disable the
    // periodic tick so we don't burn cycles for the common no-scan case.
    OSThread::disable();
#endif
}

ProcessMessage RawRecvControlModule::handleReceived(const meshtastic_MeshPacket &mp)
{
    // Only act on packets addressed directly to us.
    if (!nodeDB || mp.to != nodeDB->getNodeNum()) return ProcessMessage::CONTINUE;
    if (mp.which_payload_variant != meshtastic_MeshPacket_decoded_tag) return ProcessMessage::CONTINUE;
    if (mp.decoded.portnum != (meshtastic_PortNum)PORTNUM_RAW_RECV) return ProcessMessage::CONTINUE;

    const size_t n = mp.decoded.payload.size;
    if (n < 1) return ProcessMessage::STOP;

    // Observation packets ride the same portnum on the host link; filter
    // them out so an observation echoed back by a misbehaving host can't
    // trigger ENABLE by accident.  Recognise both v1 (legacy 32-byte) and
    // v2 (current 49-byte) headers — the firmware no longer emits v1, but
    // an older host build round-tripping a v1 capture must still be ignored.
    const uint8_t cmd = mp.decoded.payload.bytes[0];
    if (n >= RAW_RECV_OBS_HEADER_LEN && cmd == RAW_RECV_OBS_VERSION) {
        return ProcessMessage::CONTINUE;
    }
    if (n >= RAW_RECV_OBS_HEADER_LEN_V1 && cmd == RAW_RECV_OBS_VERSION_V1) {
        return ProcessMessage::CONTINUE;
    }

    switch (cmd) {
    case RAW_RECV_CMD_ENABLE: {
        LOG_INFO("RawRecv: ENABLE");
        rawRecvSetEnabled(true);
        break;
    }
    case RAW_RECV_CMD_DISABLE: {
        LOG_INFO("RawRecv: DISABLE");
        rawRecvSetEnabled(false);
        break;
    }
    case RAW_RECV_CMD_STATUS: {
        meshtastic_MeshPacket *reply = allocDataPacket();
        if (!reply) return ProcessMessage::STOP;
        reply->to                    = nodeDB->getNodeNum();
        reply->which_payload_variant = meshtastic_MeshPacket_decoded_tag;
        reply->decoded.portnum       = (meshtastic_PortNum)PORTNUM_RAW_RECV;
        reply->decoded.payload.bytes[0] = rawRecvIsEnabled() ? 1 : 0;
        reply->decoded.payload.bytes[1] = RAW_RECV_OBS_VERSION;
        reply->decoded.payload.size     = 2;
        LOG_INFO("RawRecv: STATUS enabled=%d", (int)rawRecvIsEnabled());
        if (service) service->sendToPhone(reply);
        else packetPool.release(reply);
        break;
    }
#if HAS_RAW_RECV_SCAN
    case RAW_RECV_CMD_SCAN: {
        // Payload: [0x05, slot_count u8, slot_count × {cf u32, sf u8, bw u16, dwell u16}].
        // Each slot is 9 bytes packed little-endian.
        if (n < 2) {
            LOG_WARN("RawRecv: SCAN truncated (no slot count)");
            break;
        }
        const uint8_t requested = mp.decoded.payload.bytes[1];
        const uint8_t count = (requested > RAW_RECV_SCAN_MAX_SLOTS) ? RAW_RECV_SCAN_MAX_SLOTS : requested;
        const size_t expected = 2 + (size_t)count * 9;
        if (n < expected) {
            LOG_WARN("RawRecv: SCAN payload short — got %u bytes, need %u", (unsigned)n, (unsigned)expected);
            break;
        }
        if (_scanRunning) {
            LOG_WARN("RawRecv: SCAN refused — scan already running");
            sendScanStatusReply(getFrom(&mp));
            break;
        }
        // Parse slot table.
        for (uint8_t i = 0; i < count; ++i) {
            const uint8_t *p = &mp.decoded.payload.bytes[2 + (size_t)i * 9];
            RawRecvScanSlot &slot = _scanSlots[i];
            slot.cf_hz   = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
            slot.sf      = p[4];
            slot.bw_khz  = (uint16_t)p[5] | ((uint16_t)p[6] << 8);
            slot.dwell_ms = (uint16_t)p[7] | ((uint16_t)p[8] << 8);
            // Sanity-clamp dwell to a 50ms floor — anything shorter is below
            // the LoRa packet airtime at SF12 and won't yield observations.
            if (slot.dwell_ms < 50) slot.dwell_ms = 50;
        }
        _scanSlotCount = count;
        _scanCurrent = 0;
        _scanRunning = (count > 0);

        // Engage Blackout's runtime mute so any user-originated TX during
        // the scan window is dropped at the gate (the radio is off the
        // operator's channel anyway, but defence-in-depth).
        if (_scanRunning && blackoutModule) {
            _scanMutedBlackout = !blackoutModule->isActive();
            if (_scanMutedBlackout) blackoutModule->setRuntimeMute(true);
        } else {
            _scanMutedBlackout = false;
        }

        LOG_INFO("RawRecv: SCAN starting %u slot(s)", (unsigned)_scanSlotCount);
        sendScanStatusReply(getFrom(&mp));
        if (_scanRunning) {
            // Wake the OSThread immediately for slot 0 — runOnce() will
            // call scanBegin and then schedule the next tick at dwell_ms.
            setIntervalFromNow(0);
            OSThread::enabled = true;
        }
        break;
    }
    case RAW_RECV_CMD_SCAN_STATUS: {
        sendScanStatusReply(getFrom(&mp));
        break;
    }
    case RAW_RECV_CMD_SCAN_ABORT: {
        LOG_INFO("RawRecv: SCAN_ABORT");
        stopScan();
        sendScanStatusReply(getFrom(&mp));
        break;
    }
#endif
    default:
        LOG_WARN("RawRecv: unknown command byte 0x%02x", cmd);
        break;
    }

    return ProcessMessage::STOP;
}

#if HAS_RAW_RECV_SCAN

int32_t RawRecvControlModule::runOnce()
{
    if (!_scanRunning) {
        return disable();
    }
    if (_scanCurrent >= _scanSlotCount) {
        // Final slot completed; restore radio + clear blackout cooperator.
        stopScan();
        return disable();
    }
    const RawRecvScanSlot &slot = _scanSlots[_scanCurrent];
    bool ok = false;
    if (RadioLibInterface::instance) {
        ok = RadioLibInterface::instance->scanBegin(slot.cf_hz, slot.sf, slot.bw_khz);
    }
    if (!ok) {
        LOG_WARN("RawRecv: scanBegin failed at slot %u (cf=%u sf=%u bw=%u) — aborting",
                 (unsigned)_scanCurrent, (unsigned)slot.cf_hz, (unsigned)slot.sf, (unsigned)slot.bw_khz);
        stopScan();
        return disable();
    }
    LOG_INFO("RawRecv: scan slot %u/%u cf=%u sf=%u bw=%u dwell=%u",
             (unsigned)(_scanCurrent + 1), (unsigned)_scanSlotCount,
             (unsigned)slot.cf_hz, (unsigned)slot.sf, (unsigned)slot.bw_khz, (unsigned)slot.dwell_ms);
    _scanCurrent++;
    return (int32_t)slot.dwell_ms;
}

void RawRecvControlModule::stopScan()
{
    if (_scanRunning) {
        if (RadioLibInterface::instance) {
            (void)RadioLibInterface::instance->scanEnd();
        }
        if (_scanMutedBlackout && blackoutModule) {
            blackoutModule->setRuntimeMute(false);
            _scanMutedBlackout = false;
        }
    }
    _scanRunning = false;
    _scanCurrent = 0;
    _scanSlotCount = 0;
}

void RawRecvControlModule::sendScanStatusReply(NodeNum to)
{
    meshtastic_MeshPacket *reply = allocDataPacket();
    if (!reply) return;
    reply->to                    = to;
    reply->which_payload_variant = meshtastic_MeshPacket_decoded_tag;
    reply->decoded.portnum       = (meshtastic_PortNum)PORTNUM_RAW_RECV;
    reply->decoded.payload.bytes[0] = RAW_RECV_CMD_SCAN_STATUS;
    reply->decoded.payload.bytes[1] = _scanRunning ? 1 : 0;
    reply->decoded.payload.bytes[2] = _scanCurrent;
    reply->decoded.payload.bytes[3] = _scanSlotCount;
    reply->decoded.payload.size     = 4;
    if (service) service->sendToPhone(reply);
    else packetPool.release(reply);
}

#endif // HAS_RAW_RECV_SCAN
