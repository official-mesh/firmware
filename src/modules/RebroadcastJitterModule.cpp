// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 The Official Mesh Admin

#include "RebroadcastJitterModule.h"
#include "MeshService.h"
#include "NodeDB.h"
#include "PrivatePortnums.h"
#include "Router.h"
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
static const char *rbjStateFileName = "/prefs/rbj.dat";
static constexpr uint32_t RBJ_STATE_MAGIC = 0x524A4954u; // 'R','J','I','T'
static constexpr uint8_t RBJ_STATE_VER = 1;

struct RbjStateBin {
    uint32_t magic;
    uint8_t version;
    uint8_t enabled;
    uint8_t jitterMs;
    uint8_t _pad;
};

static bool rbjStateLoad(RbjStateBin &s)
{
    memset(&s, 0, sizeof(s));
    concurrency::LockGuard g(spiLock);
    auto f = FSCom.open(rbjStateFileName, FILE_O_READ);
    if (!f)
        return false;
    bool ok = ((size_t)f.read((uint8_t *)&s, sizeof(s)) == sizeof(s));
    f.close();
    return ok && s.magic == RBJ_STATE_MAGIC && s.version == RBJ_STATE_VER;
}

static bool rbjStateSave(const RbjStateBin &s)
{
    concurrency::LockGuard g(spiLock);
    FSCom.remove(rbjStateFileName);
    auto f = FSCom.open(rbjStateFileName, FILE_O_WRITE);
    if (!f)
        return false;
    bool ok = (f.write((const uint8_t *)&s, sizeof(s)) == sizeof(s));
    f.close();
    return ok;
}
#endif // ARCH_NRF52 && FSCom

RebroadcastJitterModule *rebroadcastJitterModule;

RebroadcastJitterModule::RebroadcastJitterModule()
    : SinglePortModule("RebroadcastJitter", (meshtastic_PortNum)PORTNUM_REBROADCAST_JITTER)
{
    isPromiscuous = false;
    loopbackOk = false;
    loadState();
}

void RebroadcastJitterModule::loadState()
{
#ifdef ARCH_ESP32
    Preferences prefs;
    prefs.begin("meshtastic", true);
    _enabled = prefs.getBool("rbjEn", false);
    _jitterMs = prefs.getUChar("rbjMs", 50);
    prefs.end();
#elif defined(ARCH_NRF52) && defined(FSCom)
    RbjStateBin s;
    if (rbjStateLoad(s)) {
        _enabled = (s.enabled != 0);
        _jitterMs = s.jitterMs;
    }
#endif
    LOG_INFO("RebroadcastJitter: loaded state enabled=%d jitter=+/-%dms", _enabled, _jitterMs);
}

void RebroadcastJitterModule::saveState()
{
#ifdef ARCH_ESP32
    Preferences prefs;
    prefs.begin("meshtastic", false);
    prefs.putBool("rbjEn", _enabled);
    prefs.putUChar("rbjMs", _jitterMs);
    prefs.end();
#elif defined(ARCH_NRF52) && defined(FSCom)
    RbjStateBin s;
    s.magic = RBJ_STATE_MAGIC;
    s.version = RBJ_STATE_VER;
    s.enabled = _enabled ? 1 : 0;
    s.jitterMs = _jitterMs;
    s._pad = 0;
    rbjStateSave(s);
#endif
}

void RebroadcastJitterModule::notifyScreen()
{
#if HAS_SCREEN
    UIFrameEvent e;
    e.action = UIFrameEvent::Action::REGENERATE_FRAMESET;
    notifyObservers(&e);
#endif
}

ProcessMessage RebroadcastJitterModule::handleReceived(const meshtastic_MeshPacket &mp)
{
    if (mp.to != nodeDB->getNodeNum())
        return ProcessMessage::CONTINUE;

    if (mp.decoded.payload.size < 1) {
        LOG_WARN("RebroadcastJitter: empty payload, ignoring");
        return ProcessMessage::STOP;
    }

    uint8_t cmd = mp.decoded.payload.bytes[0];

    switch (cmd) {
    case RBJ_CMD_ENABLE:
        if (!_enabled) {
            _enabled = true;
            saveState();
            LOG_INFO("RebroadcastJitter: enabled (+/-%dms)", _jitterMs);
            notifyScreen();
        } else {
            LOG_INFO("RebroadcastJitter: already enabled");
        }
        break;

    case RBJ_CMD_DISABLE:
        if (_enabled) {
            _enabled = false;
            saveState();
            LOG_INFO("RebroadcastJitter: disabled");
            notifyScreen();
        } else {
            LOG_INFO("RebroadcastJitter: already disabled");
        }
        break;

    case RBJ_CMD_SET_PARAMS:
        if (mp.decoded.payload.size < 2) {
            LOG_WARN("RebroadcastJitter: SET_PARAMS needs 2 bytes, got %d", mp.decoded.payload.size);
            break;
        }
        _jitterMs = mp.decoded.payload.bytes[1];
        saveState();
        LOG_INFO("RebroadcastJitter: jitter window set to +/-%dms", _jitterMs);
        notifyScreen();
        break;

    case RBJ_CMD_STATUS: {
        meshtastic_MeshPacket *reply = router->allocForSending();
        if (!reply) {
            LOG_WARN("RebroadcastJitter: packet pool exhausted, status reply dropped");
            break;
        }
        reply->decoded.portnum = (meshtastic_PortNum)PORTNUM_REBROADCAST_JITTER;
        reply->decoded.request_id = mp.id;
        reply->to = getFrom(&mp);
        reply->decoded.payload.bytes[0] = _enabled ? 1 : 0;
        reply->decoded.payload.bytes[1] = _jitterMs;
        reply->decoded.payload.size = 2;
        service->sendToPhone(reply);
        LOG_INFO("RebroadcastJitter: status query — enabled=%d jitter=+/-%dms", _enabled, _jitterMs);
        break;
    }

    default:
        LOG_WARN("RebroadcastJitter: unknown command 0x%02x, ignoring", cmd);
        break;
    }

    return ProcessMessage::STOP;
}

#if HAS_SCREEN
void RebroadcastJitterModule::drawFrame(OLEDDisplay *display, OLEDDisplayUiState *state, int16_t x, int16_t y)
{
    if (!screen)
        return;

    display->clear();
    display->setTextAlignment(TEXT_ALIGN_LEFT);
    display->setFont(FONT_SMALL);

    graphics::drawCommonHeader(display, x, y, "Rebroadcast Jitter");

    const int *rows = graphics::getTextPositions(display);
    int line = 1;

    char buf[32];

    snprintf(buf, sizeof(buf), "Status: %s", _enabled ? "ENABLED" : "DISABLED");
    display->drawString(x, rows[line++], buf);

    snprintf(buf, sizeof(buf), "Window: +/-%dms", _jitterMs);
    display->drawString(x, rows[line++], buf);
}
#endif
