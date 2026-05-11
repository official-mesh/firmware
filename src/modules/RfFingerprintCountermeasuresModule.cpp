// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 The Official Mesh Admin

#include "RfFingerprintCountermeasuresModule.h"
#include "MeshService.h"
#include "NodeDB.h"
#include "PrivatePortnums.h"
#include "Router.h"
#include "configuration.h"

#ifdef ARCH_ESP32
#include <Preferences.h>
#endif

#if defined(ARCH_NRF52) && defined(FSCom)
#include "concurrency/LockGuard.h"
extern concurrency::Lock *spiLock;
static const char *rffiStateFileName = "/prefs/rffi.dat";
static constexpr uint32_t RFFI_STATE_MAGIC = 0x52464649u; // 'R','F','F','I'
static constexpr uint8_t RFFI_STATE_VER    = 1;

struct RffiStateBin {
    uint32_t magic;
    uint8_t  version;
    uint8_t  enabled;
    uint8_t  ditherMask;
    uint8_t  pwrNegQ4;
    uint8_t  pwrPosQ4;
    uint8_t  preambleJitter;
    uint16_t cfMaxHz;
    uint8_t  regulatoryAck;
};

static bool rffiStateLoad(RffiStateBin &s)
{
    memset(&s, 0, sizeof(s));
    concurrency::LockGuard g(spiLock);
    auto f = FSCom.open(rffiStateFileName, FILE_O_READ);
    if (!f) return false;
    bool ok = ((size_t)f.read((uint8_t *)&s, sizeof(s)) == sizeof(s));
    f.close();
    return ok && s.magic == RFFI_STATE_MAGIC && s.version == RFFI_STATE_VER;
}

static bool rffiStateSave(const RffiStateBin &s)
{
    concurrency::LockGuard g(spiLock);
    FSCom.remove(rffiStateFileName);
    auto f = FSCom.open(rffiStateFileName, FILE_O_WRITE);
    if (!f) return false;
    bool ok = (f.write((const uint8_t *)&s, sizeof(s)) == sizeof(s));
    f.close();
    return ok;
}
#endif // ARCH_NRF52 && FSCom

RfFingerprintCountermeasuresModule *rfFingerprintCountermeasuresModule;

RfFingerprintCountermeasuresModule::RfFingerprintCountermeasuresModule()
    : SinglePortModule("RFFI", (meshtastic_PortNum)PORTNUM_RFFI_COUNTERMEASURES)
{
    isPromiscuous = false;
    loopbackOk = false;
    loadState();
}

void RfFingerprintCountermeasuresModule::loadState()
{
#ifdef ARCH_ESP32
    Preferences prefs;
    prefs.begin("rffi", true);
    _enabled        = prefs.getBool("en", false);
    _ditherMask     = prefs.getUChar("mask", 0);
    _pwrNegQ4       = prefs.getUChar("pwrN", 0x18);
    _pwrPosQ4       = prefs.getUChar("pwrP", 0x18);
    _preambleJitter = prefs.getUChar("preJ", 4);
    _cfMaxHz        = prefs.getUShort("cfHz", 200);
    _regulatoryAck  = prefs.getBool("regAck", false);
    prefs.end();
#elif defined(ARCH_NRF52) && defined(FSCom)
    RffiStateBin s;
    if (rffiStateLoad(s)) {
        _enabled        = s.enabled != 0;
        _ditherMask     = s.ditherMask;
        _pwrNegQ4       = s.pwrNegQ4;
        _pwrPosQ4       = s.pwrPosQ4;
        _preambleJitter = s.preambleJitter;
        _cfMaxHz        = s.cfMaxHz;
        _regulatoryAck  = s.regulatoryAck != 0;
    }
#endif
}

void RfFingerprintCountermeasuresModule::saveState()
{
#ifdef ARCH_ESP32
    Preferences prefs;
    prefs.begin("rffi", false);
    prefs.putBool("en", _enabled);
    prefs.putUChar("mask", _ditherMask);
    prefs.putUChar("pwrN", _pwrNegQ4);
    prefs.putUChar("pwrP", _pwrPosQ4);
    prefs.putUChar("preJ", _preambleJitter);
    prefs.putUShort("cfHz", _cfMaxHz);
    prefs.putBool("regAck", _regulatoryAck);
    prefs.end();
#elif defined(ARCH_NRF52) && defined(FSCom)
    RffiStateBin s = {RFFI_STATE_MAGIC, RFFI_STATE_VER, (uint8_t)(_enabled ? 1 : 0),
                       _ditherMask, _pwrNegQ4, _pwrPosQ4, _preambleJitter, _cfMaxHz,
                       (uint8_t)(_regulatoryAck ? 1 : 0)};
    rffiStateSave(s);
#endif
}

ProcessMessage RfFingerprintCountermeasuresModule::handleReceived(const meshtastic_MeshPacket &mp)
{
    if (!nodeDB || mp.to != nodeDB->getNodeNum()) return ProcessMessage::CONTINUE;
    if (mp.decoded.payload.size < 1) return ProcessMessage::STOP;

    const uint8_t cmd = mp.decoded.payload.bytes[0];
    switch (cmd) {
    case RFFI_CMD_ENABLE: {
        if (mp.decoded.payload.size < 2) {
            sendEnableAck(mp, 0);
            break;
        }
        if (!_regulatoryAck) {
            LOG_WARN("RFFI: ENABLE refused — regulatory ack not yet given");
            sendEnableAck(mp, 0);
            break;
        }
        _ditherMask = mp.decoded.payload.bytes[1];
        _enabled = true;
        saveState();
        LOG_INFO("RFFI: ENABLE mask=0x%02x", (unsigned)_ditherMask);
        sendEnableAck(mp, 1);
        break;
    }
    case RFFI_CMD_DISABLE: {
        _enabled = false;
        saveState();
        LOG_INFO("RFFI: DISABLE");
        sendDisableAck(mp);
        break;
    }
    case RFFI_CMD_SET_PARAMS: {
        // Payload: [0x03, pwrN_q4 u8, pwrP_q4 u8, preamble_jitter u8, cf_max_hz u16 LE]
        if (mp.decoded.payload.size < 6) {
            sendSetParamsAck(mp, 0);
            break;
        }
        _pwrNegQ4       = mp.decoded.payload.bytes[1];
        _pwrPosQ4       = mp.decoded.payload.bytes[2];
        _preambleJitter = mp.decoded.payload.bytes[3];
        _cfMaxHz        = (uint16_t)mp.decoded.payload.bytes[4] |
                          ((uint16_t)mp.decoded.payload.bytes[5] << 8);
        saveState();
        LOG_INFO("RFFI: SET_PARAMS pwr-=%u pwr+=%u preJ=%u cfHz=%u (Q4 dB; Hz)",
                 (unsigned)_pwrNegQ4, (unsigned)_pwrPosQ4,
                 (unsigned)_preambleJitter, (unsigned)_cfMaxHz);
        sendSetParamsAck(mp, 1);
        break;
    }
    case RFFI_CMD_STATUS:
        sendStatus(mp);
        break;
    case RFFI_CMD_REGULATORY_ACK: {
        // Payload: [0x05, 0xCE, 0x52].  Anything else is rejected.
        const bool match = (mp.decoded.payload.size >= 3 &&
                            mp.decoded.payload.bytes[1] == RFFI_REG_ACK_MAGIC0 &&
                            mp.decoded.payload.bytes[2] == RFFI_REG_ACK_MAGIC1);
        if (match) {
            _regulatoryAck = true;
            saveState();
            LOG_INFO("RFFI: REGULATORY_ACK accepted");
            sendRegAck(mp, 1);
        } else {
            LOG_WARN("RFFI: REGULATORY_ACK bad magic — rejected");
            sendRegAck(mp, 0);
        }
        break;
    }
    default:
        LOG_WARN("RFFI: unknown command 0x%02x", cmd);
        break;
    }

    return ProcessMessage::STOP;
}

void RfFingerprintCountermeasuresModule::sendEnableAck(const meshtastic_MeshPacket &mp, uint8_t ok)
{
    meshtastic_MeshPacket *reply = router->allocForSending();
    if (!reply) return;
    reply->decoded.portnum = (meshtastic_PortNum)PORTNUM_RFFI_COUNTERMEASURES;
    reply->decoded.request_id = mp.id;
    reply->to = getFrom(&mp);
    reply->decoded.payload.bytes[0] = RFFI_CMD_ENABLE;
    reply->decoded.payload.bytes[1] = ok;
    reply->decoded.payload.size = 2;
    if (service) service->sendToPhone(reply);
    else packetPool.release(reply);
}

void RfFingerprintCountermeasuresModule::sendDisableAck(const meshtastic_MeshPacket &mp)
{
    meshtastic_MeshPacket *reply = router->allocForSending();
    if (!reply) return;
    reply->decoded.portnum = (meshtastic_PortNum)PORTNUM_RFFI_COUNTERMEASURES;
    reply->decoded.request_id = mp.id;
    reply->to = getFrom(&mp);
    reply->decoded.payload.bytes[0] = RFFI_CMD_DISABLE;
    reply->decoded.payload.bytes[1] = 1;
    reply->decoded.payload.size = 2;
    if (service) service->sendToPhone(reply);
    else packetPool.release(reply);
}

void RfFingerprintCountermeasuresModule::sendSetParamsAck(const meshtastic_MeshPacket &mp, uint8_t ok)
{
    meshtastic_MeshPacket *reply = router->allocForSending();
    if (!reply) return;
    reply->decoded.portnum = (meshtastic_PortNum)PORTNUM_RFFI_COUNTERMEASURES;
    reply->decoded.request_id = mp.id;
    reply->to = getFrom(&mp);
    reply->decoded.payload.bytes[0] = RFFI_CMD_SET_PARAMS;
    reply->decoded.payload.bytes[1] = ok;
    reply->decoded.payload.size = 2;
    if (service) service->sendToPhone(reply);
    else packetPool.release(reply);
}

void RfFingerprintCountermeasuresModule::sendStatus(const meshtastic_MeshPacket &mp)
{
    meshtastic_MeshPacket *reply = router->allocForSending();
    if (!reply) return;
    reply->decoded.portnum = (meshtastic_PortNum)PORTNUM_RFFI_COUNTERMEASURES;
    reply->decoded.request_id = mp.id;
    reply->to = getFrom(&mp);
    reply->decoded.payload.bytes[0] = RFFI_CMD_STATUS;
    reply->decoded.payload.bytes[1] = _enabled ? _ditherMask : 0;
    reply->decoded.payload.bytes[2] = _pwrNegQ4;
    reply->decoded.payload.bytes[3] = _pwrPosQ4;
    reply->decoded.payload.bytes[4] = _preambleJitter;
    reply->decoded.payload.bytes[5] = (uint8_t)(_cfMaxHz & 0xff);
    reply->decoded.payload.bytes[6] = (uint8_t)((_cfMaxHz >> 8) & 0xff);
    reply->decoded.payload.bytes[7] = _regulatoryAck ? 1 : 0;
    reply->decoded.payload.size = 8;
    if (service) service->sendToPhone(reply);
    else packetPool.release(reply);
}

void RfFingerprintCountermeasuresModule::sendRegAck(const meshtastic_MeshPacket &mp, uint8_t ok)
{
    meshtastic_MeshPacket *reply = router->allocForSending();
    if (!reply) return;
    reply->decoded.portnum = (meshtastic_PortNum)PORTNUM_RFFI_COUNTERMEASURES;
    reply->decoded.request_id = mp.id;
    reply->to = getFrom(&mp);
    reply->decoded.payload.bytes[0] = RFFI_CMD_REGULATORY_ACK;
    reply->decoded.payload.bytes[1] = ok;
    reply->decoded.payload.size = 2;
    if (service) service->sendToPhone(reply);
    else packetPool.release(reply);
}
