// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 The Official Mesh Admin

#include "PanicButtonModule.h"
#include "MeshService.h"
#include "NodeDB.h"
#include "PrivatePortnums.h"
#include "Router.h"
#include "configuration.h"
#include "main.h"
#include "modules/BlackoutModule.h"

#if HAS_SCREEN
#include "graphics/Screen.h"
extern graphics::Screen *screen;
#endif

#ifdef ARCH_ESP32
#include <Preferences.h>
#endif

#if defined(ARCH_NRF52) && defined(FSCom)
#include "concurrency/LockGuard.h"
extern concurrency::Lock *spiLock;
static const char *panicStateFileName = "/prefs/panic.dat";
static constexpr uint32_t PANIC_STATE_MAGIC = 0x504E4943u; // 'P','N','I','C'
static constexpr uint8_t PANIC_STATE_VER = 1;

struct PanicStateBin {
    uint32_t magic;
    uint8_t version;
    uint8_t engaged;
    uint8_t _pad0;
    uint8_t _pad1;
};

static bool panicStateLoad(PanicStateBin &s)
{
    memset(&s, 0, sizeof(s));
    concurrency::LockGuard g(spiLock);
    auto f = FSCom.open(panicStateFileName, FILE_O_READ);
    if (!f)
        return false;
    bool ok = ((size_t)f.read((uint8_t *)&s, sizeof(s)) == sizeof(s));
    f.close();
    return ok && s.magic == PANIC_STATE_MAGIC && s.version == PANIC_STATE_VER;
}

static bool panicStateSave(const PanicStateBin &s)
{
    concurrency::LockGuard g(spiLock);
    FSCom.remove(panicStateFileName);
    auto f = FSCom.open(panicStateFileName, FILE_O_WRITE);
    if (!f)
        return false;
    bool ok = (f.write((const uint8_t *)&s, sizeof(s)) == sizeof(s));
    f.close();
    return ok;
}
#endif // ARCH_NRF52 && FSCom

PanicButtonModule *panicButtonModule;

PanicButtonModule::PanicButtonModule()
    : SinglePortModule("PanicButton", (meshtastic_PortNum)PORTNUM_PANIC_BUTTON), OSThread("PanicButton")
{
    isPromiscuous = false;
    loopbackOk = false;
    loadState();
    if (inputBroker)
        _inputObserver.observe(inputBroker);
    // Idle until something arms us.
    setIntervalFromNow(60000);
}

void PanicButtonModule::loadState()
{
    bool engaged = false;
#ifdef ARCH_ESP32
    Preferences prefs;
    prefs.begin("meshtastic", true);
    engaged = prefs.getBool("panicEng", false);
    prefs.end();
#elif defined(ARCH_NRF52) && defined(FSCom)
    PanicStateBin s;
    if (panicStateLoad(s))
        engaged = (s.engaged != 0);
#endif
    _state = engaged ? ENGAGED : IDLE;
    LOG_INFO("PanicButton: loaded state %s", _state == ENGAGED ? "ENGAGED" : "IDLE");
}

void PanicButtonModule::saveState()
{
    const bool engaged = (_state == ENGAGED);
#ifdef ARCH_ESP32
    Preferences prefs;
    prefs.begin("meshtastic", false);
    if (engaged)
        prefs.putBool("panicEng", true);
    else
        prefs.remove("panicEng");
    prefs.end();
#elif defined(ARCH_NRF52) && defined(FSCom)
    if (engaged) {
        PanicStateBin s = {};
        s.magic = PANIC_STATE_MAGIC;
        s.version = PANIC_STATE_VER;
        s.engaged = 1;
        panicStateSave(s);
    } else {
        concurrency::LockGuard g(spiLock);
        FSCom.remove(panicStateFileName);
    }
#endif
}

void PanicButtonModule::triggerPanic()
{
    if (_state != IDLE) {
        LOG_INFO("PanicButton: triggerPanic ignored (state=%u)", (unsigned)_state);
        return;
    }
    _state = PENDING;
    _armAtMsec = millis() + PANIC_PENDING_MSEC;
    LOG_WARN("PanicButton: ARMED — committing in %u ms unless aborted", (unsigned)PANIC_PENDING_MSEC);
#if HAS_SCREEN
    if (screen)
        screen->showSimpleBanner("PANIC ARMED\nPress to abort", PANIC_BANNER_PENDING_MSEC);
#endif
    setIntervalFromNow(PANIC_PENDING_MSEC + 50);
}

void PanicButtonModule::abort()
{
    if (_state != PENDING) {
        LOG_DEBUG("PanicButton: abort ignored (state=%u)", (unsigned)_state);
        return;
    }
    _state = IDLE;
    _armAtMsec = 0;
    LOG_INFO("PanicButton: ABORTED");
#if HAS_SCREEN
    if (screen)
        screen->showSimpleBanner("Panic aborted", PANIC_BANNER_ABORTED_MSEC);
#endif
    setIntervalFromNow(60000);
}

void PanicButtonModule::commit()
{
    LOG_WARN("PanicButton: COMMIT — rotating identity and engaging sticky blackout");

    // Step 1: rotate the privacy identity if privacy mode is on.  If it isn't,
    // there's nothing to rotate (no ghost identity is in play and the original
    // keypair is the only one) — we still proceed to blackout, which is the
    // more important half of the primitive.
    if (nodeDB && nodeDB->isPrivacyModeEnabled()) {
        if (!nodeDB->rotatePrivacyIdentity()) {
            LOG_WARN("PanicButton: rotatePrivacyIdentity() returned false — continuing to blackout");
        }
    } else {
        LOG_INFO("PanicButton: privacy mode not active, skipping identity rotation");
    }

    // Step 2: engage sticky blackout.  This is the load-bearing step — once
    // sticky is set, the device stays RF-silent across reboots until an
    // explicit DISARM (from the wire) lifts it.
    if (blackoutModule) {
        blackoutModule->setStickyState(true);
    } else {
        LOG_ERROR("PanicButton: blackoutModule null at commit — silence not engaged");
    }

    _state = ENGAGED;
    _armAtMsec = 0;
    saveState();

#if HAS_SCREEN
    if (screen)
        screen->showSimpleBanner("PANIC\nENGAGED", PANIC_BANNER_ENGAGED_MSEC);
#endif

    setIntervalFromNow(60000);
}

void PanicButtonModule::disarm()
{
    if (_state != ENGAGED) {
        LOG_DEBUG("PanicButton: disarm ignored (state=%u)", (unsigned)_state);
        return;
    }
    LOG_INFO("PanicButton: DISARM — clearing sticky blackout (identity stays rotated)");
    if (blackoutModule)
        blackoutModule->setStickyState(false);
    _state = IDLE;
    saveState();
#if HAS_SCREEN
    if (screen)
        screen->showSimpleBanner("Panic disarmed", PANIC_BANNER_DISARMED_MSEC);
#endif
}

int PanicButtonModule::handleInputEvent(const InputEvent *event)
{
    // Any input event during the abort window cancels the pending commit.
    // Returning 0 means we don't consume the event — other observers still see
    // it normally.  No-op when not PENDING, so the observer is cheap on the
    // hot path.
    if (_state == PENDING) {
        LOG_INFO("PanicButton: input event during PENDING — aborting");
        abort();
    }
    return 0;
}

int32_t PanicButtonModule::runOnce()
{
    if (_state != PENDING)
        return 60000;

    const uint32_t now = millis();
    if ((int32_t)(_armAtMsec - now) <= 0) {
        commit();
        return 60000;
    }
    return (int32_t)(_armAtMsec - now);
}

ProcessMessage PanicButtonModule::handleReceived(const meshtastic_MeshPacket &mp)
{
    if (mp.to != nodeDB->getNodeNum())
        return ProcessMessage::CONTINUE;

    if (mp.decoded.payload.size < 1) {
        LOG_WARN("PanicButton: empty payload, ignoring");
        return ProcessMessage::STOP;
    }

    uint8_t cmd = mp.decoded.payload.bytes[0];
    switch (cmd) {
    case PANIC_CMD_ARM:
        LOG_INFO("PanicButton: ARM via wire");
        triggerPanic();
        break;
    case PANIC_CMD_ABORT:
        LOG_INFO("PanicButton: ABORT via wire");
        abort();
        break;
    case PANIC_CMD_DISARM:
        LOG_INFO("PanicButton: DISARM via wire");
        disarm();
        break;
    case PANIC_CMD_STATUS:
        sendStatus(mp);
        break;
    default:
        LOG_WARN("PanicButton: unknown command 0x%02x, ignoring", cmd);
        break;
    }
    return ProcessMessage::STOP;
}

void PanicButtonModule::sendStatus(const meshtastic_MeshPacket &mp)
{
    meshtastic_MeshPacket *reply = router->allocForSending();
    if (!reply) {
        LOG_WARN("PanicButton: packet pool exhausted, status reply dropped");
        return;
    }
    reply->decoded.portnum = (meshtastic_PortNum)PORTNUM_PANIC_BUTTON;
    reply->decoded.request_id = mp.id;
    reply->to = getFrom(&mp);

    uint8_t pendingSecs = 0;
    if (_state == PENDING) {
        const uint32_t now = millis();
        const int32_t remaining = (int32_t)(_armAtMsec - now);
        if (remaining > 0)
            pendingSecs = (uint8_t)((remaining + 999) / 1000);
    }
    const uint8_t blackoutSticky = (blackoutModule && blackoutModule->isSticky()) ? 1 : 0;

    reply->decoded.payload.bytes[0] = PANIC_CMD_STATUS;
    reply->decoded.payload.bytes[1] = (uint8_t)_state;
    reply->decoded.payload.bytes[2] = pendingSecs;
    reply->decoded.payload.bytes[3] = blackoutSticky;
    reply->decoded.payload.size = 4;
    service->sendToPhone(reply);
    LOG_INFO("PanicButton: status state=%u pending_s=%u blackout_sticky=%u", (unsigned)_state, (unsigned)pendingSecs,
             (unsigned)blackoutSticky);
}
