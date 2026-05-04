// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 The Official Mesh Admin

#include "BlackoutModule.h"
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
static const char *blackoutStateFileName = "/prefs/blackout.dat";
static constexpr uint32_t BLACKOUT_STATE_MAGIC = 0x424C4B54u; // 'B','L','K','T'
static constexpr uint8_t BLACKOUT_STATE_VER = 1;

struct BlackoutStateBin {
    uint32_t magic;
    uint8_t version;
    uint8_t enabled;
    uint8_t _pad0;
    uint8_t _pad1;
};

static bool blackoutStateLoad(BlackoutStateBin &s)
{
    memset(&s, 0, sizeof(s));
    concurrency::LockGuard g(spiLock);
    auto f = FSCom.open(blackoutStateFileName, FILE_O_READ);
    if (!f)
        return false;
    bool ok = ((size_t)f.read((uint8_t *)&s, sizeof(s)) == sizeof(s));
    f.close();
    return ok && s.magic == BLACKOUT_STATE_MAGIC && s.version == BLACKOUT_STATE_VER;
}

static bool blackoutStateSave(const BlackoutStateBin &s)
{
    concurrency::LockGuard g(spiLock);
    FSCom.remove(blackoutStateFileName);
    auto f = FSCom.open(blackoutStateFileName, FILE_O_WRITE);
    if (!f)
        return false;
    bool ok = (f.write((const uint8_t *)&s, sizeof(s)) == sizeof(s));
    f.close();
    return ok;
}

static void blackoutStateErase()
{
    concurrency::LockGuard g(spiLock);
    FSCom.remove(blackoutStateFileName);
}
#endif // ARCH_NRF52 && FSCom

BlackoutModule *blackoutModule;

BlackoutModule::BlackoutModule() : SinglePortModule("Blackout", (meshtastic_PortNum)PORTNUM_BLACKOUT)
{
    isPromiscuous = false;
    loopbackOk = false;
    loadState();
}

void BlackoutModule::loadState()
{
#ifdef ARCH_ESP32
    Preferences prefs;
    prefs.begin("meshtastic", true);
    // Only a single persisted key: when set, boot into blackout.  The runtime
    // ENABLE form (sticky=0) leaves this unset so the device boots unmuted.
    bool persisted = prefs.getBool("blackout", false);
    prefs.end();
    _enabled = persisted;
    _sticky = persisted;
#elif defined(ARCH_NRF52) && defined(FSCom)
    BlackoutStateBin s;
    if (blackoutStateLoad(s)) {
        _enabled = (s.enabled != 0);
        _sticky = _enabled;
    }
#endif
    LOG_INFO("Blackout: loaded state enabled=%d sticky=%d", _enabled, _sticky);
}

void BlackoutModule::saveState()
{
#ifdef ARCH_ESP32
    Preferences prefs;
    prefs.begin("meshtastic", false);
    prefs.putBool("blackout", true);
    prefs.end();
#elif defined(ARCH_NRF52) && defined(FSCom)
    BlackoutStateBin s;
    s.magic = BLACKOUT_STATE_MAGIC;
    s.version = BLACKOUT_STATE_VER;
    s.enabled = 1;
    s._pad0 = 0;
    s._pad1 = 0;
    blackoutStateSave(s);
#endif
}

void BlackoutModule::clearPersistedState()
{
#ifdef ARCH_ESP32
    Preferences prefs;
    prefs.begin("meshtastic", false);
    prefs.remove("blackout");
    prefs.end();
#elif defined(ARCH_NRF52) && defined(FSCom)
    blackoutStateErase();
#endif
}

void BlackoutModule::setStickyState(bool active)
{
    _enabled = active;
    if (active) {
        _sticky = true;
        saveState();
        LOG_INFO("Blackout: programmatic ENABLE (sticky)");
    } else {
        _sticky = false;
        clearPersistedState();
        LOG_INFO("Blackout: programmatic DISABLE (sticky cleared)");
    }
}

void BlackoutModule::sendStatus(const meshtastic_MeshPacket &mp)
{
    meshtastic_MeshPacket *reply = router->allocForSending();
    if (!reply) {
        LOG_WARN("Blackout: packet pool exhausted, status reply dropped");
        return;
    }
    reply->decoded.portnum = (meshtastic_PortNum)PORTNUM_BLACKOUT;
    reply->decoded.request_id = mp.id;
    reply->to = getFrom(&mp);
    reply->decoded.payload.bytes[0] = _enabled ? 1 : 0;
    reply->decoded.payload.bytes[1] = _sticky ? 1 : 0;
    reply->decoded.payload.size = 2;
    service->sendToPhone(reply);
    LOG_INFO("Blackout: status query — enabled=%d sticky=%d", _enabled, _sticky);
}

ProcessMessage BlackoutModule::handleReceived(const meshtastic_MeshPacket &mp)
{
    if (mp.to != nodeDB->getNodeNum())
        return ProcessMessage::CONTINUE;

    if (mp.decoded.payload.size < 1) {
        LOG_WARN("Blackout: empty payload, ignoring");
        return ProcessMessage::STOP;
    }

    uint8_t cmd = mp.decoded.payload.bytes[0];
    // Second byte (optional) is the sticky flag.  Treated as 0 when absent so
    // older callers that send single-byte ENABLE/DISABLE still work for the
    // runtime-only path.
    bool sticky = (mp.decoded.payload.size >= 2) && (mp.decoded.payload.bytes[1] != 0);

    switch (cmd) {
    case BLACKOUT_CMD_ENABLE:
        _enabled = true;
        if (sticky) {
            _sticky = true;
            saveState();
            LOG_INFO("Blackout: ENABLED (sticky — persists across reboot)");
        } else {
            _sticky = false;
            LOG_INFO("Blackout: ENABLED (runtime only)");
        }
        break;

    case BLACKOUT_CMD_DISABLE:
        _enabled = false;
        if (sticky) {
            // Clear the persisted flag as well, so a reboot comes up unmuted.
            _sticky = false;
            clearPersistedState();
            LOG_INFO("Blackout: DISABLED (sticky cleared — boots unmuted)");
        } else {
            LOG_INFO("Blackout: DISABLED (runtime only; persisted flag untouched)");
        }
        break;

    case BLACKOUT_CMD_STATUS:
        sendStatus(mp);
        break;

    default:
        LOG_WARN("Blackout: unknown command 0x%02x, ignoring", cmd);
        break;
    }

    return ProcessMessage::STOP;
}
