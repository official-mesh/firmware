// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 The Official Mesh Admin

#include "OriginatorTxJitterModule.h"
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
static const char *otjStateFileName = "/prefs/otj.dat";
static constexpr uint32_t OTJ_STATE_MAGIC = 0x4F544A49u; // 'O','T','J','I'
static constexpr uint8_t OTJ_STATE_VER = 1;

struct OtjStateBin {
    uint32_t magic;
    uint8_t version;
    uint8_t enabled;
    uint8_t jitterMs;
    uint8_t _pad;
};

static bool otjStateLoad(OtjStateBin &s)
{
    memset(&s, 0, sizeof(s));
    concurrency::LockGuard g(spiLock);
    auto f = FSCom.open(otjStateFileName, FILE_O_READ);
    if (!f)
        return false;
    bool ok = ((size_t)f.read((uint8_t *)&s, sizeof(s)) == sizeof(s));
    f.close();
    return ok && s.magic == OTJ_STATE_MAGIC && s.version == OTJ_STATE_VER;
}

static bool otjStateSave(const OtjStateBin &s)
{
    concurrency::LockGuard g(spiLock);
    FSCom.remove(otjStateFileName);
    auto f = FSCom.open(otjStateFileName, FILE_O_WRITE);
    if (!f)
        return false;
    bool ok = (f.write((const uint8_t *)&s, sizeof(s)) == sizeof(s));
    f.close();
    return ok;
}
#endif // ARCH_NRF52 && FSCom

OriginatorTxJitterModule *originatorTxJitterModule;

OriginatorTxJitterModule::OriginatorTxJitterModule()
    : SinglePortModule("OriginatorTxJitter", (meshtastic_PortNum)PORTNUM_ORIGINATOR_JITTER),
      OSThread("OriginatorTxJitter")
{
    isPromiscuous = false;
    loopbackOk = false;
    loadState();
    // Idle until something gets queued; runOnce returns INT32_MAX-equivalent on empty.
    setIntervalFromNow(60000);
}

OriginatorTxJitterModule::~OriginatorTxJitterModule()
{
    for (auto &e : _deferred) {
        if (e.packet)
            packetPool.release(e.packet);
    }
    _deferred.clear();
}

void OriginatorTxJitterModule::loadState()
{
#ifdef ARCH_ESP32
    Preferences prefs;
    prefs.begin("meshtastic", true);
    _enabled = prefs.getBool("otjEn", false);
    _jitterMs = prefs.getUChar("otjMs", 100);
    prefs.end();
#elif defined(ARCH_NRF52) && defined(FSCom)
    OtjStateBin s;
    if (otjStateLoad(s)) {
        _enabled = (s.enabled != 0);
        _jitterMs = s.jitterMs;
    }
#endif
    LOG_INFO("OriginatorTxJitter: loaded state enabled=%d jitter=[0,+%d]ms", _enabled, _jitterMs);
}

void OriginatorTxJitterModule::saveState()
{
#ifdef ARCH_ESP32
    Preferences prefs;
    prefs.begin("meshtastic", false);
    prefs.putBool("otjEn", _enabled);
    prefs.putUChar("otjMs", _jitterMs);
    prefs.end();
#elif defined(ARCH_NRF52) && defined(FSCom)
    OtjStateBin s;
    s.magic = OTJ_STATE_MAGIC;
    s.version = OTJ_STATE_VER;
    s.enabled = _enabled ? 1 : 0;
    s.jitterMs = _jitterMs;
    s._pad = 0;
    otjStateSave(s);
#endif
}

void OriginatorTxJitterModule::notifyScreen()
{
#if HAS_SCREEN
    UIFrameEvent e;
    e.action = UIFrameEvent::Action::REGENERATE_FRAMESET;
    notifyObservers(&e);
#endif
}

bool OriginatorTxJitterModule::maybeDefer(meshtastic_MeshPacket *p)
{
    if (!_enabled || _jitterMs == 0)
        return false;
    if (_deferred.size() >= OTJ_MAX_DEFERRED) {
        LOG_WARN("OriginatorTxJitter: queue full (%u), passing 0x%08x through immediately", (unsigned)_deferred.size(), p->id);
        return false;
    }
    uint32_t delay = (uint32_t)random(0, (long)_jitterMs + 1);
    uint32_t sendAfter = millis() + delay;
    _deferred.push_back({p, sendAfter});
    LOG_DEBUG("OriginatorTxJitter: deferring 0x%08x by %ums", p->id, delay);
    rescheduleWake();
    return true;
}

void OriginatorTxJitterModule::rescheduleWake()
{
    uint32_t now = millis();
    int32_t soonest = INT32_MAX;
    for (auto &e : _deferred) {
        int32_t r = (int32_t)(e.sendAfterMsec - now);
        if (r < soonest)
            soonest = r;
    }
    if (soonest == INT32_MAX)
        setIntervalFromNow(60000);
    else
        setIntervalFromNow(soonest > 0 ? (uint32_t)soonest : 0);
}

int32_t OriginatorTxJitterModule::runOnce()
{
    if (_deferred.empty())
        return 60000;

    uint32_t now = millis();
    int32_t nextDue = INT32_MAX;

    for (auto it = _deferred.begin(); it != _deferred.end();) {
        if ((int32_t)(it->sendAfterMsec - now) <= 0) {
            meshtastic_MeshPacket *p = it->packet;
            it = _deferred.erase(it);
            if (router) {
                LOG_DEBUG("OriginatorTxJitter: releasing 0x%08x", p->id);
                router->send(p);
            } else {
                LOG_WARN("OriginatorTxJitter: no router, dropping 0x%08x", p->id);
                packetPool.release(p);
            }
        } else {
            int32_t remaining = (int32_t)(it->sendAfterMsec - now);
            if (remaining < nextDue)
                nextDue = remaining;
            ++it;
        }
    }

    return _deferred.empty() ? 60000 : nextDue;
}

ProcessMessage OriginatorTxJitterModule::handleReceived(const meshtastic_MeshPacket &mp)
{
    if (mp.to != nodeDB->getNodeNum())
        return ProcessMessage::CONTINUE;

    if (mp.decoded.payload.size < 1) {
        LOG_WARN("OriginatorTxJitter: empty payload, ignoring");
        return ProcessMessage::STOP;
    }

    uint8_t cmd = mp.decoded.payload.bytes[0];

    switch (cmd) {
    case OTJ_CMD_ENABLE:
        if (!_enabled) {
            _enabled = true;
            saveState();
            LOG_INFO("OriginatorTxJitter: enabled ([0,+%d]ms)", _jitterMs);
            notifyScreen();
        } else {
            LOG_INFO("OriginatorTxJitter: already enabled");
        }
        break;

    case OTJ_CMD_DISABLE:
        if (_enabled) {
            _enabled = false;
            saveState();
            LOG_INFO("OriginatorTxJitter: disabled");
            notifyScreen();
        } else {
            LOG_INFO("OriginatorTxJitter: already disabled");
        }
        break;

    case OTJ_CMD_SET_PARAMS:
        if (mp.decoded.payload.size < 2) {
            LOG_WARN("OriginatorTxJitter: SET_PARAMS needs 2 bytes, got %d", mp.decoded.payload.size);
            break;
        }
        _jitterMs = mp.decoded.payload.bytes[1];
        saveState();
        LOG_INFO("OriginatorTxJitter: jitter window set to [0,+%d]ms", _jitterMs);
        notifyScreen();
        break;

    case OTJ_CMD_STATUS: {
        meshtastic_MeshPacket *reply = router->allocForSending();
        if (!reply) {
            LOG_WARN("OriginatorTxJitter: packet pool exhausted, status reply dropped");
            break;
        }
        reply->decoded.portnum = (meshtastic_PortNum)PORTNUM_ORIGINATOR_JITTER;
        reply->decoded.request_id = mp.id;
        reply->to = getFrom(&mp);
        reply->decoded.payload.bytes[0] = _enabled ? 1 : 0;
        reply->decoded.payload.bytes[1] = _jitterMs;
        reply->decoded.payload.size = 2;
        service->sendToPhone(reply);
        LOG_INFO("OriginatorTxJitter: status query — enabled=%d jitter=[0,+%d]ms", _enabled, _jitterMs);
        break;
    }

    default:
        LOG_WARN("OriginatorTxJitter: unknown command 0x%02x, ignoring", cmd);
        break;
    }

    return ProcessMessage::STOP;
}

#if HAS_SCREEN
void OriginatorTxJitterModule::drawFrame(OLEDDisplay *display, OLEDDisplayUiState *state, int16_t x, int16_t y)
{
    if (!screen)
        return;

    display->clear();
    display->setTextAlignment(TEXT_ALIGN_LEFT);
    display->setFont(FONT_SMALL);

    graphics::drawCommonHeader(display, x, y, "Originator TX Jitter");

    const int *rows = graphics::getTextPositions(display);
    int line = 1;

    char buf[32];

    snprintf(buf, sizeof(buf), "Status: %s", _enabled ? "ENABLED" : "DISABLED");
    display->drawString(x, rows[line++], buf);

    snprintf(buf, sizeof(buf), "Window: [0,+%dms]", _jitterMs);
    display->drawString(x, rows[line++], buf);

    snprintf(buf, sizeof(buf), "Queued: %u", (unsigned)_deferred.size());
    display->drawString(x, rows[line++], buf);
}
#endif
