// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 The Official Mesh Admin

#pragma once

#include "PrivatePortnums.h"
#include "SinglePortModule.h"
#include "concurrency/OSThread.h"

/**
 * Command byte: read the radio's latched device-error bitmap.
 *
 * Reply (4 bytes, sent to phone):
 *   byte[0]      = 0x01
 *   byte[1]      = chip_family (0=unknown, 1=SX126x, 2=LR11x0)
 *                  — host correlates this with the bit definitions below
 *                    to decode `errors_lo`/`errors_hi`.
 *   bytes[2..3]  = errors (u16 LE; chip-specific layout)
 *
 * SX126x bit layout (per Semtech DS_SX1261-2):
 *   bit 0 = RC64K calibration error
 *   bit 1 = RC13M calibration error
 *   bit 2 = PLL calibration error
 *   bit 3 = ADC calibration error
 *   bit 4 = image-rejection calibration error
 *   bit 5 = XOSC start error
 *   bit 6 = PLL lock error
 *   bit 8 = PA ramp error
 *
 * LR11x0 bit layout (per Semtech UM_LR1110):
 *   bit 0 = LF RC calibration error
 *   bit 1 = HF RC calibration error
 *   bit 2 = ADC calibration error
 *   bit 3 = PLL calibration error
 *   bit 4 = image-rejection calibration error
 *   bit 5 = HF XOSC start error
 *   bit 6 = LF XOSC start error
 *   bit 7 = PLL lock error
 *
 * A non-zero bitmap is informational, not fatal — the chip latches
 * cumulative errors since the last clear. Read periodically and clear
 * to detect new failures.
 */
#define RADIODIAG_CMD_GET_ERRORS 0x01

/**
 * Command byte: clear the latched device-error bitmap.
 *
 * Reply (2 bytes):
 *   byte[0] = 0x02
 *   byte[1] = ok (1 = cleared, 0 = unsupported / SPI failure)
 */
#define RADIODIAG_CMD_CLEAR_ERRORS 0x02

/**
 * A3 windowed jamming / channel-utilisation detector
 * (HAS_RADIO_DIAG_WINDOWED, cap-hi bit 1).
 *
 * The detector samples the radio's CAD probe (`isChannelActive()`) at
 * 1 Hz, plus the RadioLibInterface's running rx-error counter
 * (`rxBad`).  A rolling window (default 60 s) maintains:
 *
 *   * cad_busy_pct       = CAD-busy / total samples × 100
 *   * rx_err_per_min     = rxBad delta over the window, scaled to /min
 *
 * When either exceeds an operator-configured threshold a `PUSH_ALERT`
 * reply is emitted toward the phone — the host (meshbot's
 * `runtime/jamming.py`) decides whether to engage BlackoutModule's
 * runtime mute or fail over to FskSideChannelModule.
 *
 * Thresholds are not persisted across reboot (transient operator
 * preference); STATUS replies report the live config so the host can
 * re-prime on reconnect if needed.
 */
#define RADIODIAG_CMD_SET_THRESHOLDS 0x03
#define RADIODIAG_CMD_PUSH_ALERT     0x04
#define RADIODIAG_CMD_GET_METRICS    0x05

/// Alert kinds in PUSH_ALERT replies.
#define RADIODIAG_ALERT_KIND_JAM      1
#define RADIODIAG_ALERT_KIND_CU       2
#define RADIODIAG_ALERT_KIND_COMBINED 3

/// Minimum window size (smaller windows are too noisy).
#define RADIODIAG_MIN_WIN_SECS 5
/// Maximum window size (larger eats RAM for the ring buffer).
#define RADIODIAG_MAX_WIN_SECS 600

/// Minimum interval between auto-emitted PUSH_ALERTs from the same kind
/// — prevents alert storms while the threshold remains exceeded.
#define RADIODIAG_ALERT_DEBOUNCE_MS 30000

/**
 * RadioDiagnosticsModule — surfaces the radio chip's latched
 * device-error bitmap (calibration failures, PLL lock failures,
 * XOSC start failures, etc.) for diagnostic purposes.
 *
 * Both SX126x and LR11x0 expose the same conceptual feature; this
 * module abstracts the per-chip differences via virtuals on
 * `RadioInterface`. The host gets a chip_family byte alongside the
 * bitmap and decodes accordingly. Local-only — replies go via
 * `sendToPhone`, never on the air.
 *
 * Controlled via packets on portnum PORTNUM_RADIO_DIAGNOSTICS (363).
 */
class RadioDiagnosticsModule : public SinglePortModule
#if HAS_RADIO_DIAG_WINDOWED
                              , private concurrency::OSThread
#endif
{
  public:
    RadioDiagnosticsModule();

    virtual ProcessMessage handleReceived(const meshtastic_MeshPacket &mp) override;

#if HAS_RADIO_DIAG_WINDOWED
  protected:
    virtual int32_t runOnce() override;

  private:
    /// Operator-configurable thresholds.  All transient (no NVS).
    uint16_t _winSecs              = 60;
    /// CRC-error ratio threshold: when (rxBad / (rxBad + rxGood)) over
    /// the window exceeds this, fire CU alert.  We reuse the
    /// "cad_busy_pct" wire-format slot (the underlying metric is
    /// "errored-receive ratio" which carries the same "channel looks
    /// hostile" signal a CAD-busy ratio would).  Default 80%.
    uint8_t  _cadBusyPctThresh     = 80;
    uint8_t  _rxErrPerMinThresh    = 30;   // 30 bad pkts/min → alert

    /// Rolling-window snapshots taken at window start; deltas computed
    /// at window close.  Both come from RadioLibInterface counters
    /// (free running, never reset by us).
    uint32_t _rxBadAtWindowStart   = 0;
    uint32_t _rxGoodAtWindowStart  = 0;
    uint32_t _windowStartedAtMs    = 0;
    uint32_t _lastAlertAtMs        = 0;
    /// Latched metrics for the most recent completed window — what
    /// GET_METRICS reports.
    uint8_t  _lastCadBusyPct       = 0;
    uint8_t  _lastRxErrPerMin      = 0;

    void sampleAndMaybeAlert();
    void resetWindow(uint32_t nowMs);
    void sendThresholdsAck(const meshtastic_MeshPacket &mp, uint8_t ok);
    void sendMetrics(const meshtastic_MeshPacket &mp);
    void emitAlert(uint8_t alertKind, uint8_t cadPct, uint8_t rxErrPerMin);
#endif

    void sendErrors(const meshtastic_MeshPacket &mp);
    void sendClearAck(const meshtastic_MeshPacket &mp);
};

extern RadioDiagnosticsModule *radioDiagnosticsModule;
