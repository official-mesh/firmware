// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 The Official Mesh Admin

#include "CoverTrafficModule.h"
#include "MeshService.h"
#include "NodeDB.h"
#include "PrivatePortnums.h"
#include "Router.h"
#include "airtime.h"
#include "configuration.h"
#include "main.h"

#if HAS_SCREEN
#include "graphics/ScreenFonts.h"
#include "graphics/SharedUIDisplay.h"
extern graphics::Screen *screen;
#endif

#ifdef ARCH_ESP32
#include <Preferences.h>
#endif

#if defined(ARCH_NRF52) && defined(FSCom)
#include "concurrency/LockGuard.h"
extern concurrency::Lock *spiLock;
static const char *ctStateFileName = "/prefs/ct.dat";
static constexpr uint32_t CT_STATE_MAGIC = 0x43545246u; // 'C','T','R','F'
static constexpr uint8_t CT_STATE_VER = 1;

struct CtStateBin {
    uint32_t magic;
    uint8_t version;
    uint8_t enabled;
    uint16_t intervalSecs;
};

static bool ctStateLoad(CtStateBin &s)
{
    memset(&s, 0, sizeof(s));
    concurrency::LockGuard g(spiLock);
    auto f = FSCom.open(ctStateFileName, FILE_O_READ);
    if (!f)
        return false;
    bool ok = ((size_t)f.read((uint8_t *)&s, sizeof(s)) == sizeof(s));
    f.close();
    return ok && s.magic == CT_STATE_MAGIC && s.version == CT_STATE_VER;
}

static bool ctStateSave(const CtStateBin &s)
{
    concurrency::LockGuard g(spiLock);
    FSCom.remove(ctStateFileName);
    auto f = FSCom.open(ctStateFileName, FILE_O_WRITE);
    if (!f)
        return false;
    bool ok = (f.write((const uint8_t *)&s, sizeof(s)) == sizeof(s));
    f.close();
    return ok;
}
#endif // ARCH_NRF52 && FSCom

CoverTrafficModule *coverTrafficModule;

CoverTrafficModule::CoverTrafficModule()
    : SinglePortModule("CoverTraffic", (meshtastic_PortNum)PORTNUM_COVER_TRAFFIC),
      OSThread("CoverTraffic")
{
    isPromiscuous = false;
    loopbackOk = false;
    loadState();
    // Don't fire immediately on boot — wait one full interval first.
    setIntervalFromNow(nextIntervalMs());
}

void CoverTrafficModule::loadState()
{
#ifdef ARCH_ESP32
    Preferences prefs;
    prefs.begin("meshtastic", true);
    _enabled = prefs.getBool("ctEn", false);
    _intervalSecs = prefs.getUShort("ctInterval", 300);
    prefs.end();
#elif defined(ARCH_NRF52) && defined(FSCom)
    CtStateBin s;
    if (ctStateLoad(s)) {
        _enabled = (s.enabled != 0);
        _intervalSecs = s.intervalSecs;
    }
#endif
    if (_intervalSecs < CT_MIN_INTERVAL_SECS)
        _intervalSecs = 300;
    LOG_INFO("CoverTraffic: loaded state enabled=%d interval=%ds", _enabled, _intervalSecs);
}

void CoverTrafficModule::saveState()
{
#ifdef ARCH_ESP32
    Preferences prefs;
    prefs.begin("meshtastic", false);
    prefs.putBool("ctEn", _enabled);
    prefs.putUShort("ctInterval", _intervalSecs);
    prefs.end();
#elif defined(ARCH_NRF52) && defined(FSCom)
    CtStateBin s;
    s.magic = CT_STATE_MAGIC;
    s.version = CT_STATE_VER;
    s.enabled = _enabled ? 1 : 0;
    s.intervalSecs = _intervalSecs;
    ctStateSave(s);
#endif
}

void CoverTrafficModule::notifyScreen()
{
#if HAS_SCREEN
    UIFrameEvent e;
    e.action = UIFrameEvent::Action::REGENERATE_FRAMESET;
    notifyObservers(&e);
#endif
}

int32_t CoverTrafficModule::nextIntervalMs() const
{
    uint32_t base = (uint32_t)_intervalSecs * 1000UL;
    uint32_t jitter = base / 5; // 20% of the interval
    // Uniform random in [base - jitter/2, base + jitter/2]
    return (int32_t)(base - jitter / 2 + (uint32_t)random(0, (long)jitter + 1));
}

void CoverTrafficModule::sendCoverPacket()
{
    if (!airTime->isTxAllowedAirUtil()) {
        LOG_DEBUG("CoverTraffic: TX not allowed by air util, skipping");
        return;
    }

    meshtastic_MeshPacket *p = router->allocForSending();
    if (!p) {
        LOG_WARN("CoverTraffic: packet pool exhausted, skipping");
        return;
    }

    p->to = NODENUM_BROADCAST;
    p->decoded.portnum = (meshtastic_PortNum)PORTNUM_COVER_TRAFFIC;
    p->priority = meshtastic_MeshPacket_Priority_BACKGROUND;

    // Random payload length 4–32 bytes (clamped to DATA_PAYLOAD_LEN for safety)
    uint8_t payloadLen = (uint8_t)min((int)32, (int)meshtastic_Constants_DATA_PAYLOAD_LEN);
    payloadLen = (uint8_t)(4 + random(0, payloadLen - 4 + 1));
    for (uint8_t i = 0; i < payloadLen; i++) {
        p->decoded.payload.bytes[i] = (uint8_t)random(0, 256);
    }
    p->decoded.payload.size = payloadLen;

    LOG_DEBUG("CoverTraffic: injecting %u-byte cover packet", payloadLen);
    service->sendToMesh(p, RX_SRC_LOCAL);
}

int32_t CoverTrafficModule::runOnce()
{
    if (_enabled) {
        sendCoverPacket();
    }
    return nextIntervalMs();
}

ProcessMessage CoverTrafficModule::handleReceived(const meshtastic_MeshPacket &mp)
{
    // Two kinds of packet land here (this is a SinglePortModule on 355, so every
    // inbound packet is already on our port):
    //   1. Random broadcast dummies — ours or another node's — with no request_id.
    //   2. Control commands addressed directly to this node (ENABLE/DISABLE/STATUS/…).
    //
    // Drop (1) silently with STOP so random bytes never reach the phone or get
    // misread as a short command opcode.  Let (2) fall through to the switch.
    if (mp.to != nodeDB->getNodeNum()) {
        LOG_DEBUG("CoverTraffic: discarding broadcast cover packet from 0x%08x", mp.from);
        return ProcessMessage::STOP;
    }

    if (mp.decoded.payload.size < 1) {
        LOG_WARN("CoverTraffic: empty payload, ignoring");
        return ProcessMessage::STOP;
    }

    uint8_t cmd = mp.decoded.payload.bytes[0];

    switch (cmd) {
    case CT_CMD_ENABLE:
        if (!_enabled) {
            _enabled = true;
            saveState();
            LOG_INFO("CoverTraffic: enabled (interval=%ds)", _intervalSecs);
            notifyScreen();
        } else {
            LOG_INFO("CoverTraffic: already enabled");
        }
        break;

    case CT_CMD_DISABLE:
        if (_enabled) {
            _enabled = false;
            saveState();
            LOG_INFO("CoverTraffic: disabled");
            notifyScreen();
        } else {
            LOG_INFO("CoverTraffic: already disabled");
        }
        break;

    case CT_CMD_SET_PARAMS: {
        if (mp.decoded.payload.size < 3) {
            LOG_WARN("CoverTraffic: SET_PARAMS needs 3 bytes, got %d", mp.decoded.payload.size);
            break;
        }
        uint16_t secs = (uint16_t)mp.decoded.payload.bytes[1] |
                        ((uint16_t)mp.decoded.payload.bytes[2] << 8);
        if (secs < CT_MIN_INTERVAL_SECS) {
            LOG_WARN("CoverTraffic: interval %ds below minimum %ds, clamping", secs, CT_MIN_INTERVAL_SECS);
            secs = CT_MIN_INTERVAL_SECS;
        }
        _intervalSecs = secs;
        saveState();
        LOG_INFO("CoverTraffic: interval set to %ds", _intervalSecs);
        notifyScreen();
        break;
    }

    case CT_CMD_STATUS: {
        meshtastic_MeshPacket *reply = router->allocForSending();
        if (!reply) {
            LOG_WARN("CoverTraffic: packet pool exhausted, status reply dropped");
            break;
        }
        reply->decoded.portnum = (meshtastic_PortNum)PORTNUM_COVER_TRAFFIC;
        reply->decoded.request_id = mp.id;
        reply->to = getFrom(&mp);
        reply->decoded.payload.bytes[0] = _enabled ? 1 : 0;
        reply->decoded.payload.bytes[1] = _intervalSecs & 0xff;
        reply->decoded.payload.bytes[2] = (_intervalSecs >> 8) & 0xff;
        reply->decoded.payload.size = 3;
        service->sendToPhone(reply);
        LOG_INFO("CoverTraffic: status query — enabled=%d interval=%ds", _enabled, _intervalSecs);
        break;
    }

    default:
        LOG_WARN("CoverTraffic: unknown command 0x%02x, ignoring", cmd);
        break;
    }

    return ProcessMessage::STOP;
}

#if HAS_SCREEN
void CoverTrafficModule::drawFrame(OLEDDisplay *display, OLEDDisplayUiState *state, int16_t x, int16_t y)
{
    if (!screen)
        return;

    display->clear();
    display->setTextAlignment(TEXT_ALIGN_LEFT);
    display->setFont(FONT_SMALL);

    graphics::drawCommonHeader(display, x, y, "Cover Traffic");

    const int *rows = graphics::getTextPositions(display);
    int line = 1;

    char buf[32];

    snprintf(buf, sizeof(buf), "Status: %s", _enabled ? "ENABLED" : "DISABLED");
    display->drawString(x, rows[line++], buf);

    if (_intervalSecs >= 60) {
        snprintf(buf, sizeof(buf), "Interval: ~%dm", _intervalSecs / 60);
    } else {
        snprintf(buf, sizeof(buf), "Interval: ~%ds", _intervalSecs);
    }
    display->drawString(x, rows[line++], buf);
}
#endif
