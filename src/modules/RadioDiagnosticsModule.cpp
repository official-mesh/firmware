// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 The Official Mesh Admin

#include "RadioDiagnosticsModule.h"
#include "MeshService.h"
#include "NodeDB.h"
#include "PrivatePortnums.h"
#include "RadioLibInterface.h"
#include "Router.h"
#include "configuration.h"

RadioDiagnosticsModule *radioDiagnosticsModule;

RadioDiagnosticsModule::RadioDiagnosticsModule()
    : SinglePortModule("RadioDiagnostics", (meshtastic_PortNum)PORTNUM_RADIO_DIAGNOSTICS)
#if HAS_RADIO_DIAG_WINDOWED
    , concurrency::OSThread("RadioDiagWin")
#endif
{
    isPromiscuous = false;
    loopbackOk = false;
#if HAS_RADIO_DIAG_WINDOWED
    // Sample once per second; cheap and matches the LoRa / CAD timescales.
    setIntervalFromNow(1000);
#endif
}

void RadioDiagnosticsModule::sendErrors(const meshtastic_MeshPacket &mp)
{
    uint8_t family = 0;
    uint16_t errors = 0;
    bool ok = false;
    if (RadioLibInterface::instance != nullptr) {
        family = RadioLibInterface::instance->getRadioFamily();
        ok = RadioLibInterface::instance->getDeviceErrors(&errors);
    }

    meshtastic_MeshPacket *reply = router->allocForSending();
    if (!reply) {
        LOG_WARN("RadioDiag: packet pool exhausted, GET_ERRORS reply dropped");
        return;
    }
    reply->decoded.portnum = (meshtastic_PortNum)PORTNUM_RADIO_DIAGNOSTICS;
    reply->decoded.request_id = mp.id;
    reply->to = getFrom(&mp);
    reply->decoded.payload.bytes[0] = RADIODIAG_CMD_GET_ERRORS;
    reply->decoded.payload.bytes[1] = family;
    reply->decoded.payload.bytes[2] = (uint8_t)(errors & 0xff);
    reply->decoded.payload.bytes[3] = (uint8_t)((errors >> 8) & 0xff);
    reply->decoded.payload.size = 4;
    service->sendToPhone(reply);

    if (ok)
        LOG_INFO("RadioDiag: GET_ERRORS family=%u bitmap=0x%04x", (unsigned)family, errors);
    else
        LOG_WARN("RadioDiag: GET_ERRORS unsupported / SPI failure");
}

void RadioDiagnosticsModule::sendClearAck(const meshtastic_MeshPacket &mp)
{
    bool ok = false;
    if (RadioLibInterface::instance != nullptr)
        ok = RadioLibInterface::instance->clearDeviceErrors();

    meshtastic_MeshPacket *reply = router->allocForSending();
    if (!reply) {
        LOG_WARN("RadioDiag: packet pool exhausted, CLEAR_ERRORS reply dropped");
        return;
    }
    reply->decoded.portnum = (meshtastic_PortNum)PORTNUM_RADIO_DIAGNOSTICS;
    reply->decoded.request_id = mp.id;
    reply->to = getFrom(&mp);
    reply->decoded.payload.bytes[0] = RADIODIAG_CMD_CLEAR_ERRORS;
    reply->decoded.payload.bytes[1] = ok ? 1 : 0;
    reply->decoded.payload.size = 2;
    service->sendToPhone(reply);

    LOG_INFO("RadioDiag: CLEAR_ERRORS ok=%d", (int)ok);
}

ProcessMessage RadioDiagnosticsModule::handleReceived(const meshtastic_MeshPacket &mp)
{
    if (mp.to != nodeDB->getNodeNum())
        return ProcessMessage::CONTINUE;

    if (mp.decoded.payload.size < 1) {
        LOG_WARN("RadioDiag: empty payload, ignoring");
        return ProcessMessage::STOP;
    }

    uint8_t cmd = mp.decoded.payload.bytes[0];
    switch (cmd) {
    case RADIODIAG_CMD_GET_ERRORS:
        sendErrors(mp);
        break;
    case RADIODIAG_CMD_CLEAR_ERRORS:
        sendClearAck(mp);
        break;
#if HAS_RADIO_DIAG_WINDOWED
    case RADIODIAG_CMD_SET_THRESHOLDS: {
        // Payload: [0x03, win_secs u16 LE, _reserved i8, cad_busy_pct u8, rx_err_per_min u8]
        // The reserved byte was an rssi_floor_thresh in the plan but the
        // simplified detector does not use it — kept for layout stability.
        if (mp.decoded.payload.size < 6) {
            sendThresholdsAck(mp, 0);
            break;
        }
        uint16_t win = (uint16_t)mp.decoded.payload.bytes[1] |
                       ((uint16_t)mp.decoded.payload.bytes[2] << 8);
        if (win < RADIODIAG_MIN_WIN_SECS) win = RADIODIAG_MIN_WIN_SECS;
        if (win > RADIODIAG_MAX_WIN_SECS) win = RADIODIAG_MAX_WIN_SECS;
        _winSecs           = win;
        // bytes[3] reserved (was rssi_floor_thresh i8) — ignored for now.
        _cadBusyPctThresh  = mp.decoded.payload.bytes[4];
        _rxErrPerMinThresh = mp.decoded.payload.bytes[5];
        resetWindow(millis());
        sendThresholdsAck(mp, 1);
        LOG_INFO("RadioDiag: thresholds win=%us cad>%u%% rxErr>%u/min",
                 (unsigned)_winSecs, (unsigned)_cadBusyPctThresh, (unsigned)_rxErrPerMinThresh);
        break;
    }
    case RADIODIAG_CMD_GET_METRICS:
        sendMetrics(mp);
        break;
#endif
    default:
        LOG_WARN("RadioDiag: unknown command 0x%02x, ignoring", cmd);
        break;
    }

    return ProcessMessage::STOP;
}

#if HAS_RADIO_DIAG_WINDOWED

int32_t RadioDiagnosticsModule::runOnce()
{
    sampleAndMaybeAlert();
    return 1000; // re-arm for the next second
}

void RadioDiagnosticsModule::resetWindow(uint32_t nowMs)
{
    _windowStartedAtMs   = nowMs;
    _rxBadAtWindowStart  = (RadioLibInterface::instance ? RadioLibInterface::instance->rxBad  : 0);
    _rxGoodAtWindowStart = (RadioLibInterface::instance ? RadioLibInterface::instance->rxGood : 0);
}

void RadioDiagnosticsModule::sampleAndMaybeAlert()
{
    const uint32_t now = millis();
    if (_windowStartedAtMs == 0) resetWindow(now);

    // No CAD probing — calling isChannelActive() would put the radio in
    // standby (SX126x doesn't restore RX on its own) and at 1 Hz that
    // costs real packets.  We rely on the free-running rxBad / rxGood
    // counters in RadioLibInterface instead.  Both signals come from
    // the same RX hot path, so they update with no extra radio work.
    uint32_t rxBadNow = 0;
    uint32_t rxGoodNow = 0;
    if (RadioLibInterface::instance) {
        rxBadNow  = RadioLibInterface::instance->rxBad;
        rxGoodNow = RadioLibInterface::instance->rxGood;
    }

    const uint32_t elapsedMs = now - _windowStartedAtMs;
    if (elapsedMs < (uint32_t)_winSecs * 1000U) return; // window not yet full

    // Window full — compute metrics, evaluate thresholds, latch + reset.
    const uint32_t rxBadDelta  = (rxBadNow  >= _rxBadAtWindowStart)  ? (rxBadNow  - _rxBadAtWindowStart)  : 0;
    const uint32_t rxGoodDelta = (rxGoodNow >= _rxGoodAtWindowStart) ? (rxGoodNow - _rxGoodAtWindowStart) : 0;
    const uint32_t totalRx     = rxBadDelta + rxGoodDelta;
    const uint8_t cadPct = totalRx == 0
                                ? 0
                                : (uint8_t)((rxBadDelta * 100U) / totalRx);
    uint32_t rxErrPerMin = (elapsedMs == 0) ? 0 : (rxBadDelta * 60000U) / elapsedMs;
    if (rxErrPerMin > 255) rxErrPerMin = 255;

    _lastCadBusyPct  = cadPct;
    _lastRxErrPerMin = (uint8_t)rxErrPerMin;

    // Threshold evaluation.
    const bool cadAlert = (_cadBusyPctThresh > 0) && (cadPct >= _cadBusyPctThresh);
    const bool rxAlert  = (_rxErrPerMinThresh > 0) && (rxErrPerMin >= _rxErrPerMinThresh);
    if (cadAlert || rxAlert) {
        const uint8_t kind = (cadAlert && rxAlert) ? RADIODIAG_ALERT_KIND_COMBINED
                            : cadAlert            ? RADIODIAG_ALERT_KIND_CU
                                                   : RADIODIAG_ALERT_KIND_JAM;
        // Debounce so we don't spam the host while the channel is bad.
        if ((now - _lastAlertAtMs) >= RADIODIAG_ALERT_DEBOUNCE_MS) {
            emitAlert(kind, cadPct, (uint8_t)rxErrPerMin);
            _lastAlertAtMs = now;
        }
    }

    resetWindow(now);
}

void RadioDiagnosticsModule::sendThresholdsAck(const meshtastic_MeshPacket &mp, uint8_t ok)
{
    meshtastic_MeshPacket *reply = router->allocForSending();
    if (!reply) return;
    reply->decoded.portnum = (meshtastic_PortNum)PORTNUM_RADIO_DIAGNOSTICS;
    reply->decoded.request_id = mp.id;
    reply->to = getFrom(&mp);
    reply->decoded.payload.bytes[0] = RADIODIAG_CMD_SET_THRESHOLDS;
    reply->decoded.payload.bytes[1] = ok;
    reply->decoded.payload.size = 2;
    if (service) service->sendToPhone(reply);
    else packetPool.release(reply);
}

void RadioDiagnosticsModule::sendMetrics(const meshtastic_MeshPacket &mp)
{
    meshtastic_MeshPacket *reply = router->allocForSending();
    if (!reply) return;
    reply->decoded.portnum = (meshtastic_PortNum)PORTNUM_RADIO_DIAGNOSTICS;
    reply->decoded.request_id = mp.id;
    reply->to = getFrom(&mp);
    reply->decoded.payload.bytes[0] = RADIODIAG_CMD_GET_METRICS;
    reply->decoded.payload.bytes[1] = (uint8_t)(_winSecs & 0xff);
    reply->decoded.payload.bytes[2] = (uint8_t)((_winSecs >> 8) & 0xff);
    reply->decoded.payload.bytes[3] = _lastCadBusyPct;
    reply->decoded.payload.bytes[4] = _lastRxErrPerMin;
    reply->decoded.payload.bytes[5] = _cadBusyPctThresh;
    reply->decoded.payload.bytes[6] = _rxErrPerMinThresh;
    reply->decoded.payload.size = 7;
    if (service) service->sendToPhone(reply);
    else packetPool.release(reply);
}

void RadioDiagnosticsModule::emitAlert(uint8_t alertKind, uint8_t cadPct, uint8_t rxErrPerMin)
{
    meshtastic_MeshPacket *reply = router->allocForSending();
    if (!reply) return;
    reply->decoded.portnum = (meshtastic_PortNum)PORTNUM_RADIO_DIAGNOSTICS;
    reply->to = nodeDB ? nodeDB->getNodeNum() : 0;
    reply->decoded.payload.bytes[0] = RADIODIAG_CMD_PUSH_ALERT;
    reply->decoded.payload.bytes[1] = alertKind;
    reply->decoded.payload.bytes[2] = 0; // peak_rssi placeholder (unused in simplified detector)
    reply->decoded.payload.bytes[3] = cadPct;
    reply->decoded.payload.bytes[4] = rxErrPerMin;
    reply->decoded.payload.bytes[5] = (uint8_t)(_winSecs & 0xff);
    reply->decoded.payload.bytes[6] = (uint8_t)((_winSecs >> 8) & 0xff);
    reply->decoded.payload.size = 7;
    if (service) service->sendToPhone(reply);
    else packetPool.release(reply);
    LOG_WARN("RadioDiag: ALERT kind=%u cad=%u%% rxErr=%u/min",
             (unsigned)alertKind, (unsigned)cadPct, (unsigned)rxErrPerMin);
}

#endif // HAS_RADIO_DIAG_WINDOWED
