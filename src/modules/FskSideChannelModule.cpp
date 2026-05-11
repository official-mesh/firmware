// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 The Official Mesh Admin

#include "FskSideChannelModule.h"
#include "MeshService.h"
#include "NodeDB.h"
#include "PrivatePortnums.h"
#include "RadioLibInterface.h"
#include "Router.h"
#include "configuration.h"
#include "gps/RTC.h"
#include <SHA256.h>
#include <string.h>

#ifdef ARCH_ESP32
#include <Preferences.h>
#endif

#if defined(ARCH_NRF52) && defined(FSCom)
#include "concurrency/LockGuard.h"
extern concurrency::Lock *spiLock;
static const char *fskStateFileName = "/prefs/fsk.dat";
#endif

namespace
{
constexpr uint32_t FSK_STATE_MAGIC = 0x46534B53u; // 'F','S','K','S'
constexpr uint8_t FSK_STATE_VER = 1;

#pragma pack(push, 1)
struct FskStateBin {
    uint32_t magic;
    uint8_t version;
    uint8_t flags;            ///< bit 0 = key bytes are valid (key persisted)
    uint8_t configured;       ///< 1 if a CONFIGURE command was applied
    uint8_t schedule_enabled; ///< schedule on at the time of save
    uint16_t schedule_period_secs;
    uint16_t schedule_slot_duration_ms;
    uint16_t schedule_phase_offset_secs;
    uint8_t schedule_mode;
    uint8_t coalition_enabled;
    uint16_t coalition_rotation_window_secs;
    uint8_t coalition_key[FSK_COALITION_KEY_LEN]; ///< zeroed if !key_persisted
    FskParams params;                             ///< 32 bytes
};
#pragma pack(pop)

constexpr uint8_t FSK_STATE_FLAG_KEY_PERSISTED = (1u << 0);
} // namespace

FskSideChannelModule *fskSideChannelModule;

FskSideChannelModule::FskSideChannelModule()
    : SinglePortModule("FskSideChannel", (meshtastic_PortNum)PORTNUM_FSK_SIDE_CHANNEL), OSThread("FskSideChannel"),
      currentParams(fskDefaultParams())
{
    isPromiscuous = false;
    loopbackOk = false;
    loadState();
}

void FskSideChannelModule::loadState()
{
    FskStateBin s;
    bool ok = false;

#ifdef ARCH_ESP32
    Preferences prefs;
    prefs.begin("meshtastic", true);
    size_t got = prefs.getBytes("fskState", &s, sizeof(s));
    prefs.end();
    ok = (got == sizeof(s));
#elif defined(ARCH_NRF52) && defined(FSCom)
    {
        memset(&s, 0, sizeof(s));
        concurrency::LockGuard g(spiLock);
        auto f = FSCom.open(fskStateFileName, FILE_O_READ);
        if (f) {
            ok = ((size_t)f.read((uint8_t *)&s, sizeof(s)) == sizeof(s));
            f.close();
        }
    }
#endif

    if (!ok || s.magic != FSK_STATE_MAGIC || s.version != FSK_STATE_VER) {
        LOG_INFO("FSK: no persisted state, starting from defaults");
        return;
    }

    configured = s.configured != 0;
    if (configured)
        currentParams = s.params;

    schedule.enabled = s.schedule_enabled != 0;
    schedule.period_secs = s.schedule_period_secs;
    schedule.slot_duration_ms = s.schedule_slot_duration_ms;
    schedule.phase_offset_secs = s.schedule_phase_offset_secs;
    schedule.mode = s.schedule_mode;

    coalitionRotationWindowSecs = s.coalition_rotation_window_secs ? s.coalition_rotation_window_secs : 3600;

    coalitionKeyPersisted = (s.flags & FSK_STATE_FLAG_KEY_PERSISTED) != 0;
    if (coalitionKeyPersisted) {
        memcpy(coalitionKey, s.coalition_key, FSK_COALITION_KEY_LEN);
        bool nonZero = false;
        for (size_t i = 0; i < FSK_COALITION_KEY_LEN; i++) {
            if (coalitionKey[i] != 0) {
                nonZero = true;
                break;
            }
        }
        coalitionKeySet = nonZero;
        coalitionEnabled = (s.coalition_enabled != 0) && nonZero;
    } else {
        // Key was deliberately not persisted — RAM-only model. Operator must
        // re-supply the key via SET_COALITION after every reboot.
        memset(coalitionKey, 0, FSK_COALITION_KEY_LEN);
        coalitionKeySet = false;
        coalitionEnabled = false;
    }

    LOG_INFO("FSK: loaded state schedule.enabled=%d coal.enabled=%d key_persisted=%d", (int)schedule.enabled,
             (int)coalitionEnabled, (int)coalitionKeyPersisted);
}

void FskSideChannelModule::saveState()
{
    FskStateBin s;
    memset(&s, 0, sizeof(s));
    s.magic = FSK_STATE_MAGIC;
    s.version = FSK_STATE_VER;
    s.flags = coalitionKeyPersisted ? FSK_STATE_FLAG_KEY_PERSISTED : 0;
    s.configured = configured ? 1 : 0;
    s.schedule_enabled = schedule.enabled ? 1 : 0;
    s.schedule_period_secs = schedule.period_secs;
    s.schedule_slot_duration_ms = schedule.slot_duration_ms;
    s.schedule_phase_offset_secs = schedule.phase_offset_secs;
    s.schedule_mode = schedule.mode;
    s.coalition_enabled = coalitionEnabled ? 1 : 0;
    s.coalition_rotation_window_secs = coalitionRotationWindowSecs;
    if (coalitionKeyPersisted) {
        memcpy(s.coalition_key, coalitionKey, FSK_COALITION_KEY_LEN);
    }
    // else: leave s.coalition_key at zeros, which overwrites any
    // previously-persisted key bytes on flash.
    s.params = currentParams;

#ifdef ARCH_ESP32
    Preferences prefs;
    prefs.begin("meshtastic", false);
    prefs.putBytes("fskState", &s, sizeof(s));
    prefs.end();
#elif defined(ARCH_NRF52) && defined(FSCom)
    concurrency::LockGuard g(spiLock);
    FSCom.remove(fskStateFileName);
    auto f = FSCom.open(fskStateFileName, FILE_O_WRITE);
    if (f) {
        f.write((const uint8_t *)&s, sizeof(s));
        f.close();
    }
#endif
}

meshtastic_MeshPacket *FskSideChannelModule::allocReply(const meshtastic_MeshPacket &mp)
{
    meshtastic_MeshPacket *reply = router->allocForSending();
    if (!reply) {
        LOG_WARN("FSK: packet pool exhausted, reply dropped");
        return nullptr;
    }
    reply->decoded.portnum = (meshtastic_PortNum)PORTNUM_FSK_SIDE_CHANNEL;
    reply->decoded.request_id = mp.id;
    reply->to = getFrom(&mp);
    return reply;
}

void FskSideChannelModule::handleConfigure(const meshtastic_MeshPacket &mp)
{
    bool ok = false;
    if (mp.decoded.payload.size >= 1 + sizeof(FskParams)) {
        FskParams p;
        memcpy(&p, &mp.decoded.payload.bytes[1], sizeof(FskParams));
        // Minimal sanity — RadioLib will fail on out-of-range values when we
        // actually try to use them, but reject the obvious garbage early.
        if (p.bitrateBps >= 600 && p.bitrateBps <= 300000 && p.freqDevHz <= 200000 && p.rxBwHz > 0 && p.preambleBits > 0 &&
            p.syncWordLen > 0 && p.syncWordLen <= 8) {
            currentParams = p;
            configured = true;
            ok = true;
            saveState();
            LOG_INFO("FSK: CONFIGURE applied (br=%u dev=%u bw=%u syncLen=%u)", (unsigned)p.bitrateBps, (unsigned)p.freqDevHz,
                     (unsigned)p.rxBwHz, (unsigned)p.syncWordLen);
        } else {
            LOG_WARN("FSK: CONFIGURE rejected — out-of-range params");
        }
    } else {
        LOG_WARN("FSK: CONFIGURE payload too short (%u bytes)", (unsigned)mp.decoded.payload.size);
    }

    meshtastic_MeshPacket *reply = allocReply(mp);
    if (!reply)
        return;
    reply->decoded.payload.bytes[0] = FSK_CMD_CONFIGURE;
    reply->decoded.payload.bytes[1] = ok ? 1 : 0;
    reply->decoded.payload.size = 2;
    service->sendToPhone(reply);
}

void FskSideChannelModule::handleSend(const meshtastic_MeshPacket &mp)
{
    int16_t err = -1;
    uint32_t airtimeMs = 0;
    bool ok = false;

    if (currentlyInFsk) {
        LOG_WARN("FSK: SEND while already in FSK mode — rejecting");
    } else if (mp.decoded.payload.size <= 1) {
        LOG_WARN("FSK: SEND with empty body");
    } else if (RadioLibInterface::instance == nullptr) {
        LOG_WARN("FSK: SEND but radio not initialised");
    } else {
        const uint8_t *frame = &mp.decoded.payload.bytes[1];
        const size_t frameLen = mp.decoded.payload.size - 1;

        currentlyInFsk = true;
        const uint32_t t0 = millis();
        if (RadioLibInterface::instance->fskBegin(currentParams)) {
            err = RadioLibInterface::instance->fskTransmit(frame, frameLen);
            ok = (err == 0);
            if (ok) {
                framesTx++;
                LOG_INFO("FSK: SEND ok (%u bytes)", (unsigned)frameLen);
            }
            RadioLibInterface::instance->fskEnd();
        } else {
            err = -2;
            LOG_WARN("FSK: SEND fskBegin failed");
        }
        airtimeMs = millis() - t0;
        currentlyInFsk = false;
    }

    meshtastic_MeshPacket *reply = allocReply(mp);
    if (!reply)
        return;
    reply->decoded.payload.bytes[0] = FSK_CMD_SEND;
    reply->decoded.payload.bytes[1] = ok ? 1 : 0;
    reply->decoded.payload.bytes[2] = (uint8_t)(int8_t)err;
    reply->decoded.payload.bytes[3] = (uint8_t)(airtimeMs & 0xff);
    reply->decoded.payload.bytes[4] = (uint8_t)((airtimeMs >> 8) & 0xff);
    reply->decoded.payload.bytes[5] = (uint8_t)((airtimeMs >> 16) & 0xff);
    reply->decoded.payload.bytes[6] = (uint8_t)((airtimeMs >> 24) & 0xff);
    reply->decoded.payload.size = 7;
    service->sendToPhone(reply);
}

void FskSideChannelModule::deliverFrameToHost(const uint8_t *data, size_t len, int16_t rssi, const meshtastic_MeshPacket *origin)
{
    meshtastic_MeshPacket *frame = origin ? allocReply(*origin) : router->allocForSending();
    if (!frame)
        return;
    if (!origin) {
        frame->decoded.portnum = (meshtastic_PortNum)PORTNUM_FSK_SIDE_CHANNEL;
        frame->to = nodeDB->getNodeNum(); // local-only, not on the air
    }
    const size_t cap = sizeof(frame->decoded.payload.bytes);
    size_t copyLen = len;
    if (copyLen + 4 > cap)
        copyLen = cap - 4;
    frame->decoded.payload.bytes[0] = FSK_RX_FRAME_REPLY;
    frame->decoded.payload.bytes[1] = (uint8_t)(int8_t)rssi;
    frame->decoded.payload.bytes[2] = (uint8_t)copyLen;
    memcpy(&frame->decoded.payload.bytes[3], data, copyLen);
    frame->decoded.payload.size = (pb_size_t)(3 + copyLen);
    service->sendToPhone(frame);
}

void FskSideChannelModule::handleListen(const meshtastic_MeshPacket &mp)
{
    int16_t err = 0;
    uint16_t framesThisWindow = 0;

    if (currentlyInFsk) {
        LOG_WARN("FSK: LISTEN while already in FSK mode — rejecting");
        err = -1;
    } else if (mp.decoded.payload.size < 4) {
        LOG_WARN("FSK: LISTEN payload too short");
        err = -2;
    } else if (RadioLibInterface::instance == nullptr) {
        err = -3;
    } else {
        const uint16_t timeoutMs =
            (uint16_t)mp.decoded.payload.bytes[1] | ((uint16_t)mp.decoded.payload.bytes[2] << 8);
        const uint8_t maxFrames = mp.decoded.payload.bytes[3];

        currentlyInFsk = true;
        if (!RadioLibInterface::instance->fskBegin(currentParams)) {
            LOG_WARN("FSK: LISTEN fskBegin failed");
            err = -4;
        } else {
            const uint32_t deadline = millis() + (timeoutMs == 0 ? 1u : timeoutMs);
            uint8_t frameBuf[240];

            while (true) {
                int32_t remaining = (int32_t)(deadline - millis());
                if (remaining <= 0)
                    break;
                if (maxFrames != 0 && framesThisWindow >= maxFrames)
                    break;

                size_t recvLen = 0;
                int16_t rssi = 0;
                int16_t rxErr = RadioLibInterface::instance->fskReceive(frameBuf, sizeof(frameBuf), &recvLen,
                                                                        (uint32_t)remaining, &rssi);
                if (rxErr == RADIOLIB_ERR_NONE) {
                    framesRx++;
                    framesThisWindow++;
                    deliverFrameToHost(frameBuf, recvLen, rssi, &mp);
                } else if (rxErr == RADIOLIB_ERR_RX_TIMEOUT) {
                    // Window expired — normal exit.
                    break;
                } else {
                    err = rxErr;
                    LOG_WARN("FSK: LISTEN rx err=%d", rxErr);
                    break;
                }
            }

            RadioLibInterface::instance->fskEnd();
        }
        currentlyInFsk = false;
        LOG_INFO("FSK: LISTEN done — frames=%u err=%d", (unsigned)framesThisWindow, (int)err);
    }

    meshtastic_MeshPacket *done = allocReply(mp);
    if (!done)
        return;
    done->decoded.payload.bytes[0] = FSK_RX_DONE_REPLY;
    done->decoded.payload.bytes[1] = (uint8_t)(int8_t)err;
    done->decoded.payload.bytes[2] = (uint8_t)(framesThisWindow & 0xff);
    done->decoded.payload.bytes[3] = (uint8_t)((framesThisWindow >> 8) & 0xff);
    done->decoded.payload.size = 4;
    service->sendToPhone(done);
}

void FskSideChannelModule::handleStatus(const meshtastic_MeshPacket &mp)
{
    meshtastic_MeshPacket *reply = allocReply(mp);
    if (!reply)
        return;
    reply->decoded.payload.bytes[0] = FSK_CMD_STATUS;
    reply->decoded.payload.bytes[1] = currentlyInFsk ? 1 : 0;
    reply->decoded.payload.bytes[2] = (uint8_t)(framesRx & 0xff);
    reply->decoded.payload.bytes[3] = (uint8_t)((framesRx >> 8) & 0xff);
    reply->decoded.payload.bytes[4] = (uint8_t)((framesRx >> 16) & 0xff);
    reply->decoded.payload.bytes[5] = (uint8_t)((framesRx >> 24) & 0xff);
    reply->decoded.payload.bytes[6] = (uint8_t)(framesTx & 0xff);
    reply->decoded.payload.bytes[7] = (uint8_t)((framesTx >> 8) & 0xff);
    reply->decoded.payload.bytes[8] = (uint8_t)((framesTx >> 16) & 0xff);
    reply->decoded.payload.bytes[9] = (uint8_t)((framesTx >> 24) & 0xff);
    reply->decoded.payload.bytes[10] = configured ? 1 : 0;
    reply->decoded.payload.size = 11;
    service->sendToPhone(reply);
}

// ---------------- TX queue ----------------

bool FskSideChannelModule::enqueueTx(const uint8_t *data, size_t len)
{
    if (len == 0 || len > FSK_TX_QUEUE_FRAME_MAX)
        return false;
    if (txQueueCount >= FSK_TX_QUEUE_DEPTH)
        return false;
    uint8_t tail = (uint8_t)((txQueueHead + txQueueCount) % FSK_TX_QUEUE_DEPTH);
    txQueue[tail].len = (uint8_t)len;
    memcpy(txQueue[tail].data, data, len);
    txQueueCount++;
    return true;
}

bool FskSideChannelModule::popTx(PendingFrame &out)
{
    if (txQueueCount == 0)
        return false;
    out = txQueue[txQueueHead];
    txQueueHead = (uint8_t)((txQueueHead + 1) % FSK_TX_QUEUE_DEPTH);
    txQueueCount--;
    return true;
}

void FskSideChannelModule::handleEnqueueTx(const meshtastic_MeshPacket &mp)
{
    bool ok = false;
    if (mp.decoded.payload.size > 1) {
        ok = enqueueTx(&mp.decoded.payload.bytes[1], (size_t)mp.decoded.payload.size - 1);
    }
    meshtastic_MeshPacket *reply = allocReply(mp);
    if (!reply)
        return;
    reply->decoded.payload.bytes[0] = FSK_CMD_ENQUEUE_TX;
    reply->decoded.payload.bytes[1] = ok ? 1 : 0;
    reply->decoded.payload.bytes[2] = txQueueCount;
    reply->decoded.payload.size = 3;
    service->sendToPhone(reply);
}

void FskSideChannelModule::handleClearQueue(const meshtastic_MeshPacket &mp)
{
    uint8_t prev = txQueueCount;
    txQueueHead = 0;
    txQueueCount = 0;
    meshtastic_MeshPacket *reply = allocReply(mp);
    if (!reply)
        return;
    reply->decoded.payload.bytes[0] = FSK_CMD_CLEAR_QUEUE;
    reply->decoded.payload.bytes[1] = prev;
    reply->decoded.payload.size = 2;
    service->sendToPhone(reply);
}

// ---------------- Schedule (rendezvous slots) ----------------

void FskSideChannelModule::handleSetSchedule(const meshtastic_MeshPacket &mp)
{
    bool ok = false;
    if (mp.decoded.payload.size >= 9) {
        FskSchedule s;
        s.period_secs = (uint16_t)mp.decoded.payload.bytes[1] | ((uint16_t)mp.decoded.payload.bytes[2] << 8);
        s.slot_duration_ms = (uint16_t)mp.decoded.payload.bytes[3] | ((uint16_t)mp.decoded.payload.bytes[4] << 8);
        s.phase_offset_secs = (uint16_t)mp.decoded.payload.bytes[5] | ((uint16_t)mp.decoded.payload.bytes[6] << 8);
        s.mode = mp.decoded.payload.bytes[7];
        s.enabled = mp.decoded.payload.bytes[8] != 0;

        // Validate.
        bool valid = true;
        if (s.period_secs == 0)
            s.enabled = false; // 0 period = disable
        if (s.period_secs != 0 && s.phase_offset_secs >= s.period_secs)
            valid = false;
        if (s.slot_duration_ms == 0)
            valid = false;
        if (s.mode > FSK_SCHED_MODE_BOTH)
            valid = false;

        if (valid) {
            schedule = s;
            lastSlotEpochSecs = 0; // re-arm
            ok = true;
            saveState();
            LOG_INFO("FSK schedule: period=%us duration=%ums offset=%us mode=%u enabled=%d", (unsigned)s.period_secs,
                     (unsigned)s.slot_duration_ms, (unsigned)s.phase_offset_secs, (unsigned)s.mode, (int)s.enabled);
            // Wake the thread soon so it picks up the new schedule.
            setIntervalFromNow(50);
        } else {
            LOG_WARN("FSK schedule: rejected (invalid params)");
        }
    } else {
        LOG_WARN("FSK schedule: payload too short (%u)", (unsigned)mp.decoded.payload.size);
    }

    meshtastic_MeshPacket *reply = allocReply(mp);
    if (!reply)
        return;
    reply->decoded.payload.bytes[0] = FSK_CMD_SET_SCHEDULE;
    reply->decoded.payload.bytes[1] = ok ? 1 : 0;
    reply->decoded.payload.size = 2;
    service->sendToPhone(reply);
}

void FskSideChannelModule::handleGetSchedule(const meshtastic_MeshPacket &mp)
{
    meshtastic_MeshPacket *reply = allocReply(mp);
    if (!reply)
        return;
    reply->decoded.payload.bytes[0] = FSK_CMD_GET_SCHEDULE;
    reply->decoded.payload.bytes[1] = (uint8_t)(schedule.period_secs & 0xff);
    reply->decoded.payload.bytes[2] = (uint8_t)(schedule.period_secs >> 8);
    reply->decoded.payload.bytes[3] = (uint8_t)(schedule.slot_duration_ms & 0xff);
    reply->decoded.payload.bytes[4] = (uint8_t)(schedule.slot_duration_ms >> 8);
    reply->decoded.payload.bytes[5] = (uint8_t)(schedule.phase_offset_secs & 0xff);
    reply->decoded.payload.bytes[6] = (uint8_t)(schedule.phase_offset_secs >> 8);
    reply->decoded.payload.bytes[7] = schedule.mode;
    reply->decoded.payload.bytes[8] = schedule.enabled ? 1 : 0;
    reply->decoded.payload.bytes[9] = currentlyInFsk ? 1 : 0;
    reply->decoded.payload.bytes[10] = txQueueCount;
    reply->decoded.payload.size = 11;
    service->sendToPhone(reply);
}

// ---------------- Coalition-secret offset derivation ----------------

uint16_t FskSideChannelModule::computeEffectiveOffset(uint32_t now_secs) const
{
    if (!coalitionEnabled || !coalitionKeySet || coalitionRotationWindowSecs == 0 || schedule.period_secs == 0)
        return schedule.phase_offset_secs;

    const uint32_t window = now_secs / coalitionRotationWindowSecs;

    SHA256 hash;
    uint8_t digest[32];
    hash.reset();
    hash.update(coalitionKey, FSK_COALITION_KEY_LEN);
    hash.update(&window, sizeof(window));
    hash.finalize(digest, sizeof(digest));

    const uint32_t prfWord =
        (uint32_t)digest[0] | ((uint32_t)digest[1] << 8) | ((uint32_t)digest[2] << 16) | ((uint32_t)digest[3] << 24);
    return (uint16_t)(prfWord % schedule.period_secs);
}

void FskSideChannelModule::handleSetCoalition(const meshtastic_MeshPacket &mp)
{
    bool ok = false;
    if (mp.decoded.payload.size >= 36) {
        const bool wantEnabled = mp.decoded.payload.bytes[1] != 0;
        const uint16_t windowSecs =
            (uint16_t)mp.decoded.payload.bytes[2] | ((uint16_t)mp.decoded.payload.bytes[3] << 8);
        // Optional flags byte at payload[36]; legacy 36-byte payloads default to flags = 0
        // (key not persisted — preserves the deniability default).
        const uint8_t cmdFlags = (mp.decoded.payload.size >= 37) ? mp.decoded.payload.bytes[36] : 0;
        const bool wantPersistKey = (cmdFlags & FSK_FLAG_PERSIST_KEY) != 0;
        bool windowOk = (windowSecs >= FSK_COALITION_MIN_WINDOW_SECS) || (!wantEnabled && windowSecs == 0);
        if (windowOk) {
            memcpy(coalitionKey, &mp.decoded.payload.bytes[4], FSK_COALITION_KEY_LEN);
            // Track whether the key is non-zero. An all-zero key disables
            // keyed-offset derivation even if `enabled` is set.
            bool nonZero = false;
            for (size_t i = 0; i < FSK_COALITION_KEY_LEN; i++) {
                if (coalitionKey[i] != 0) {
                    nonZero = true;
                    break;
                }
            }
            coalitionKeySet = nonZero;
            coalitionRotationWindowSecs = windowSecs == 0 ? coalitionRotationWindowSecs : windowSecs;
            coalitionEnabled = wantEnabled && nonZero;
            // Persist-key bit is set only when a real key is loaded; clearing the
            // key (all-zero) implicitly clears the persist bit so saveState() will
            // overwrite any previously-stored key bytes with zeros.
            coalitionKeyPersisted = wantPersistKey && nonZero;
            ok = true;
            saveState();
            LOG_INFO("FSK coalition: enabled=%d window=%us key_set=%d key_persisted=%d", (int)coalitionEnabled,
                     (unsigned)coalitionRotationWindowSecs, (int)coalitionKeySet, (int)coalitionKeyPersisted);
            // Wake the scheduler so the new offset takes effect immediately.
            setIntervalFromNow(50);
        } else {
            LOG_WARN("FSK coalition: rejected (window %u < min %u)", (unsigned)windowSecs,
                     (unsigned)FSK_COALITION_MIN_WINDOW_SECS);
        }
    } else {
        LOG_WARN("FSK coalition: payload too short (%u)", (unsigned)mp.decoded.payload.size);
    }

    meshtastic_MeshPacket *reply = allocReply(mp);
    if (!reply)
        return;
    reply->decoded.payload.bytes[0] = FSK_CMD_SET_COALITION;
    reply->decoded.payload.bytes[1] = ok ? 1 : 0;
    reply->decoded.payload.size = 2;
    service->sendToPhone(reply);
}

void FskSideChannelModule::handleGetCoalition(const meshtastic_MeshPacket &mp)
{
    const uint32_t now = getValidTime(RTCQualityFromNet);
    const uint16_t effective = computeEffectiveOffset(now);

    meshtastic_MeshPacket *reply = allocReply(mp);
    if (!reply)
        return;
    uint8_t keyStatus = 0;
    if (coalitionKeySet)
        keyStatus |= FSK_COAL_STATUS_KEY_LOADED;
    if (coalitionKeyPersisted)
        keyStatus |= FSK_COAL_STATUS_KEY_PERSISTED;

    reply->decoded.payload.bytes[0] = FSK_CMD_GET_COALITION;
    reply->decoded.payload.bytes[1] = coalitionEnabled ? 1 : 0;
    reply->decoded.payload.bytes[2] = (uint8_t)(coalitionRotationWindowSecs & 0xff);
    reply->decoded.payload.bytes[3] = (uint8_t)(coalitionRotationWindowSecs >> 8);
    reply->decoded.payload.bytes[4] = keyStatus;
    reply->decoded.payload.bytes[5] = (uint8_t)(effective & 0xff);
    reply->decoded.payload.bytes[6] = (uint8_t)(effective >> 8);
    reply->decoded.payload.size = 7;
    service->sendToPhone(reply);
}

void FskSideChannelModule::runScheduledSlot(const meshtastic_MeshPacket *originForReplyTo)
{
    if (currentlyInFsk)
        return;
    if (RadioLibInterface::instance == nullptr)
        return;

    currentlyInFsk = true;

    if (!RadioLibInterface::instance->fskBegin(currentParams)) {
        LOG_WARN("FSK schedule: fskBegin failed");
        currentlyInFsk = false;
        return;
    }

    const uint32_t slotEnd = millis() + schedule.slot_duration_ms;
    unsigned txed = 0, rxed = 0;

    // TX phase first — drain the queue while time and mode allow.
    if (schedule.mode == FSK_SCHED_MODE_TX_IF_PENDING || schedule.mode == FSK_SCHED_MODE_BOTH) {
        while (txQueueCount > 0 && (int32_t)(slotEnd - millis()) > 0) {
            PendingFrame f;
            if (!popTx(f))
                break;
            int16_t err = RadioLibInterface::instance->fskTransmit(f.data, f.len);
            if (err == RADIOLIB_ERR_NONE) {
                framesTx++;
                txed++;
            } else {
                LOG_WARN("FSK schedule: TX err=%d (frame dropped)", err);
            }
        }
    }

    // RX phase — listen for the rest of the slot.
    if (schedule.mode == FSK_SCHED_MODE_RX || schedule.mode == FSK_SCHED_MODE_BOTH) {
        uint8_t buf[240];
        while (true) {
            int32_t remaining = (int32_t)(slotEnd - millis());
            if (remaining <= 0)
                break;
            size_t recvLen = 0;
            int16_t rssi = 0;
            int16_t rxErr = RadioLibInterface::instance->fskReceive(buf, sizeof(buf), &recvLen, (uint32_t)remaining, &rssi);
            if (rxErr == RADIOLIB_ERR_NONE) {
                framesRx++;
                rxed++;
                deliverFrameToHost(buf, recvLen, rssi, originForReplyTo);
            } else {
                break; // timeout or error — exit RX loop
            }
        }
    }

    RadioLibInterface::instance->fskEnd();
    currentlyInFsk = false;
    LOG_INFO("FSK schedule: slot complete (tx=%u rx=%u)", txed, rxed);
}

int32_t FskSideChannelModule::runOnce()
{
    if (!schedule.enabled || currentlyInFsk)
        return 1000;

    // Need synced time to align with the rest of the coalition.
    const uint32_t now = getValidTime(RTCQualityFromNet);
    if (now == 0)
        return 1000;

    if (schedule.period_secs == 0)
        return 1000;

    const uint32_t period_pos = now % schedule.period_secs;
    const uint16_t effectiveOffset = computeEffectiveOffset(now);

    if (period_pos == effectiveOffset) {
        // We're inside the boundary second of the slot. Guard against
        // re-firing the same slot if runOnce ticks more than once during it.
        if (lastSlotEpochSecs != now) {
            lastSlotEpochSecs = now;
            runScheduledSlot(nullptr); // delivered to host as local packets
        }
        // Sleep until just before the next slot.
        return (int32_t)(schedule.period_secs - 1) * 1000;
    }

    // Compute seconds until the next slot start. Use the offset that's
    // current right now; if we're close to a coalition rotation boundary
    // the offset may shift before we wake, but the runOnce poll will
    // re-evaluate and adjust on the next tick.
    int32_t until;
    if (period_pos < effectiveOffset) {
        until = (int32_t)effectiveOffset - (int32_t)period_pos;
    } else {
        until = (int32_t)schedule.period_secs - (int32_t)period_pos + (int32_t)effectiveOffset;
    }

    if (until <= 1)
        return 200; // poll fast as we approach the slot
    if (until < 10)
        return 500;
    return (until - 5) * 1000; // wake ~5 s before slot
}

ProcessMessage FskSideChannelModule::handleReceived(const meshtastic_MeshPacket &mp)
{
    if (mp.to != nodeDB->getNodeNum())
        return ProcessMessage::CONTINUE;

    if (mp.decoded.payload.size < 1) {
        LOG_WARN("FSK: empty payload, ignoring");
        return ProcessMessage::STOP;
    }

    uint8_t cmd = mp.decoded.payload.bytes[0];
    switch (cmd) {
    case FSK_CMD_CONFIGURE:
        handleConfigure(mp);
        break;
    case FSK_CMD_SEND:
        handleSend(mp);
        break;
    case FSK_CMD_LISTEN:
        handleListen(mp);
        break;
    case FSK_CMD_STATUS:
        handleStatus(mp);
        break;
    case FSK_CMD_SET_SCHEDULE:
        handleSetSchedule(mp);
        break;
    case FSK_CMD_GET_SCHEDULE:
        handleGetSchedule(mp);
        break;
    case FSK_CMD_ENQUEUE_TX:
        handleEnqueueTx(mp);
        break;
    case FSK_CMD_CLEAR_QUEUE:
        handleClearQueue(mp);
        break;
    case FSK_CMD_SET_COALITION:
        handleSetCoalition(mp);
        break;
    case FSK_CMD_GET_COALITION:
        handleGetCoalition(mp);
        break;
    default:
        LOG_WARN("FSK: unknown command 0x%02x, ignoring", cmd);
        break;
    }

    return ProcessMessage::STOP;
}
