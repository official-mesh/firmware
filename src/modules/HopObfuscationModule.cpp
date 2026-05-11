// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 The Official Mesh Admin

#include "HopObfuscationModule.h"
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
static const char *hopObfStateFileName = "/prefs/hopobf.dat";
static constexpr uint32_t HOP_OBF_STATE_MAGIC = 0x484F5046u; // 'H','O','P','F'
static constexpr uint8_t HOP_OBF_STATE_VER = 1;

struct HopObfStateBin {
    uint32_t magic;
    uint8_t version;
    uint8_t enabled;
    uint8_t freeHopChance;
    uint8_t doubleHopChance;
};

static bool hopObfStateLoad(HopObfStateBin &s)
{
    memset(&s, 0, sizeof(s));
    concurrency::LockGuard g(spiLock);
    auto f = FSCom.open(hopObfStateFileName, FILE_O_READ);
    if (!f)
        return false;
    bool ok = ((size_t)f.read((uint8_t *)&s, sizeof(s)) == sizeof(s));
    f.close();
    return ok && s.magic == HOP_OBF_STATE_MAGIC && s.version == HOP_OBF_STATE_VER;
}

static bool hopObfStateSave(const HopObfStateBin &s)
{
    concurrency::LockGuard g(spiLock);
    FSCom.remove(hopObfStateFileName); // NRF52 InternalFS requires remove before overwrite
    auto f = FSCom.open(hopObfStateFileName, FILE_O_WRITE);
    if (!f)
        return false;
    bool ok = (f.write((const uint8_t *)&s, sizeof(s)) == sizeof(s));
    f.close();
    return ok;
}
#endif // ARCH_NRF52 && FSCom

HopObfuscationModule *hopObfuscationModule;

HopObfuscationModule::HopObfuscationModule()
    : SinglePortModule("HopObfuscation", (meshtastic_PortNum)PORTNUM_HOP_OBFUSCATION)
{
    isPromiscuous = false;
    loopbackOk = false;
    loadState();
}

void HopObfuscationModule::loadState()
{
#ifdef ARCH_ESP32
    Preferences prefs;
    prefs.begin("meshtastic", true);
    _enabled = prefs.getBool("hopObfEn", false);
    _freeHopChance = prefs.getUChar("hopObfFree", 20);
    _doubleHopChance = prefs.getUChar("hopObfDbl", 10);
    prefs.end();
#elif defined(ARCH_NRF52) && defined(FSCom)
    HopObfStateBin s;
    if (hopObfStateLoad(s)) {
        _enabled = (s.enabled != 0);
        _freeHopChance = s.freeHopChance;
        _doubleHopChance = s.doubleHopChance;
    }
    // else: defaults from member initializers
#endif
    // Clamp to valid range in case of stale/corrupt storage
    if (_freeHopChance > 100)
        _freeHopChance = 20;
    if (_doubleHopChance > 100)
        _doubleHopChance = 10;
    if ((uint16_t)_freeHopChance + _doubleHopChance > 100) {
        _freeHopChance = 20;
        _doubleHopChance = 10;
    }
    LOG_INFO("HopObfuscation: loaded state enabled=%d free=%d%% double=%d%%", _enabled, _freeHopChance, _doubleHopChance);
}

void HopObfuscationModule::saveState()
{
#ifdef ARCH_ESP32
    Preferences prefs;
    prefs.begin("meshtastic", false);
    prefs.putBool("hopObfEn", _enabled);
    prefs.putUChar("hopObfFree", _freeHopChance);
    prefs.putUChar("hopObfDbl", _doubleHopChance);
    prefs.end();
#elif defined(ARCH_NRF52) && defined(FSCom)
    HopObfStateBin s;
    s.magic = HOP_OBF_STATE_MAGIC;
    s.version = HOP_OBF_STATE_VER;
    s.enabled = _enabled ? 1 : 0;
    s.freeHopChance = _freeHopChance;
    s.doubleHopChance = _doubleHopChance;
    hopObfStateSave(s);
#endif
}

void HopObfuscationModule::applyEnable()
{
    if (_enabled) {
        LOG_INFO("HopObfuscation: already enabled");
        return;
    }
    _enabled = true;
    saveState();
    LOG_INFO("HopObfuscation: enabled (free=%d%% double=%d%%)", _freeHopChance, _doubleHopChance);
    notifyScreen();
}

void HopObfuscationModule::applyDisable()
{
    if (!_enabled) {
        LOG_INFO("HopObfuscation: already disabled");
        return;
    }
    _enabled = false;
    saveState();
    LOG_INFO("HopObfuscation: disabled");
    notifyScreen();
}

void HopObfuscationModule::applySetParams(uint8_t freeHop, uint8_t doubleHop)
{
    if ((uint16_t)freeHop + doubleHop > 100) {
        LOG_WARN("HopObfuscation: param rejection — free=%d + double=%d > 100, ignoring", freeHop, doubleHop);
        return;
    }
    _freeHopChance = freeHop;
    _doubleHopChance = doubleHop;
    saveState();
    LOG_INFO("HopObfuscation: params updated free=%d%% double=%d%%", _freeHopChance, _doubleHopChance);
    notifyScreen();
}

void HopObfuscationModule::notifyScreen()
{
#if HAS_SCREEN
    UIFrameEvent e;
    e.action = UIFrameEvent::Action::REGENERATE_FRAMESET;
    notifyObservers(&e);
#endif
}

ProcessMessage HopObfuscationModule::handleReceived(const meshtastic_MeshPacket &mp)
{
    // Only respond to packets addressed directly to this node.
    if (mp.to != nodeDB->getNodeNum())
        return ProcessMessage::CONTINUE;

    if (mp.decoded.payload.size < 1) {
        LOG_WARN("HopObfuscation: empty payload, ignoring");
        return ProcessMessage::STOP;
    }

    uint8_t cmd = mp.decoded.payload.bytes[0];

    switch (cmd) {
    case HOP_OBF_CMD_ENABLE:
        applyEnable();
        break;

    case HOP_OBF_CMD_DISABLE:
        applyDisable();
        break;

    case HOP_OBF_CMD_SET_PARAMS: {
        if (mp.decoded.payload.size < 3) {
            LOG_WARN("HopObfuscation: SET_PARAMS needs 3 bytes, got %d", mp.decoded.payload.size);
            break;
        }
        uint8_t freeHop = mp.decoded.payload.bytes[1];
        uint8_t doubleHop = mp.decoded.payload.bytes[2];
        applySetParams(freeHop, doubleHop);
        break;
    }

    case HOP_OBF_CMD_STATUS: {
        meshtastic_MeshPacket *reply = router->allocForSending();
        if (!reply) {
            LOG_WARN("HopObfuscation: packet pool exhausted, status reply dropped");
            break;
        }
        reply->decoded.portnum = (meshtastic_PortNum)PORTNUM_HOP_OBFUSCATION;
        reply->decoded.request_id = mp.id;
        reply->to = getFrom(&mp);
        reply->decoded.payload.bytes[0] = _enabled ? 1 : 0;
        reply->decoded.payload.bytes[1] = _freeHopChance;
        reply->decoded.payload.bytes[2] = _doubleHopChance;
        reply->decoded.payload.size = 3;
        service->sendToPhone(reply);
        LOG_INFO("HopObfuscation: status query — enabled=%d free=%d%% double=%d%%", _enabled, _freeHopChance, _doubleHopChance);
        break;
    }

    default:
        LOG_WARN("HopObfuscation: unknown command 0x%02x, ignoring", cmd);
        break;
    }

    return ProcessMessage::STOP;
}

#if HAS_SCREEN
void HopObfuscationModule::drawFrame(OLEDDisplay *display, OLEDDisplayUiState *state, int16_t x, int16_t y)
{
    if (!screen)
        return;

    display->clear();
    display->setTextAlignment(TEXT_ALIGN_LEFT);
    display->setFont(FONT_SMALL);

    graphics::drawCommonHeader(display, x, y, "Hop Obfuscation");

    const int *rows = graphics::getTextPositions(display);
    int line = 1;

    char buf[32];

    snprintf(buf, sizeof(buf), "Status: %s", _enabled ? "ENABLED" : "DISABLED");
    display->drawString(x, rows[line++], buf);

    snprintf(buf, sizeof(buf), "Free hop:   %3d%%", _freeHopChance);
    display->drawString(x, rows[line++], buf);

    snprintf(buf, sizeof(buf), "Double hop: %3d%%", _doubleHopChance);
    display->drawString(x, rows[line++], buf);

    snprintf(buf, sizeof(buf), "Normal:     %3d%%", 100 - _freeHopChance - _doubleHopChance);
    display->drawString(x, rows[line++], buf);
}
#endif
