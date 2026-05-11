// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 The Official Mesh Admin

#include "configuration.h"

#if HAS_WIREGUARD

#include "WireGuardControlModule.h"
#include "MeshService.h"
#include "NodeDB.h"
#include "PrivatePortnums.h"
#include "Router.h"
#include "main.h"
#include "mesh/wifi/WireGuardClient.h"

#if HAS_SCREEN
#include "graphics/SharedUIDisplay.h"
#include "graphics/ScreenFonts.h"
#endif

#include <stdio.h>
#include <string.h>

WireGuardControlModule *wireGuardControlModule;

WireGuardControlModule::WireGuardControlModule()
    : SinglePortModule("WireGuardControl", (meshtastic_PortNum)PORTNUM_WIREGUARD_CONTROL)
{
    isPromiscuous = false;
    loopbackOk = false;
}

static meshtastic_MeshPacket *allocReplyTo(const meshtastic_MeshPacket &mp)
{
    meshtastic_MeshPacket *r = router->allocForSending();
    if (!r)
        return nullptr;
    r->decoded.portnum = (meshtastic_PortNum)PORTNUM_WIREGUARD_CONTROL;
    r->decoded.request_id = mp.id;
    r->to = getFrom(&mp);
    return r;
}

static void sendStatusReply(const meshtastic_MeshPacket &mp, uint8_t cmd)
{
    meshtastic_MeshPacket *reply = allocReplyTo(mp);
    if (!reply) {
        LOG_WARN("WireGuard: packet pool exhausted (status reply)");
        return;
    }

    WireGuardStatus st;
    wireGuardFillStatus(&st);

    uint8_t *out = reply->decoded.payload.bytes;
    out[0] = cmd;
    memcpy(out + 1, &st, sizeof(st));
    reply->decoded.payload.size = 1 + sizeof(st);
    service->sendToPhone(reply);
}

static void sendGetConfigReply(const meshtastic_MeshPacket &mp)
{
    meshtastic_MeshPacket *reply = allocReplyTo(mp);
    if (!reply) {
        LOG_WARN("WireGuard: packet pool exhausted (get_config reply)");
        return;
    }

    WireGuardPersistedConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    bool have = wireGuardLoadConfig(&cfg);

    // Redact secrets regardless — GET_CONFIG never leaks keys, and never
    // discloses the peer endpoint host (the next-most-sensitive field).
    memset(cfg.private_key, 0, sizeof(cfg.private_key));
    memset(cfg.preshared_key, 0, sizeof(cfg.preshared_key));
    memset(cfg.peer_endpoint_host, 0, sizeof(cfg.peer_endpoint_host));
    if (!have) {
        cfg.version = 0;  // signal "no config" to the caller
    }

    uint8_t *out = reply->decoded.payload.bytes;
    out[0] = WG_CTRL_CMD_GET_CONFIG;
    memcpy(out + 1, &cfg, sizeof(cfg));
    reply->decoded.payload.size = 1 + sizeof(cfg);
    service->sendToPhone(reply);
}

ProcessMessage WireGuardControlModule::handleReceived(const meshtastic_MeshPacket &mp)
{
    if (mp.to != nodeDB->getNodeNum())
        return ProcessMessage::CONTINUE;

    if (mp.decoded.payload.size < 1) {
        LOG_WARN("WireGuard: empty payload, ignoring");
        return ProcessMessage::STOP;
    }

    const uint8_t cmd = mp.decoded.payload.bytes[0];

    switch (cmd) {

    case WG_CTRL_CMD_ENABLE:
        LOG_INFO("WireGuard: ENABLE");
        wireGuardSetEnabled(true);
        notifyScreen();
        sendStatusReply(mp, cmd);
        break;

    case WG_CTRL_CMD_DISABLE:
        LOG_INFO("WireGuard: DISABLE");
        wireGuardSetEnabled(false);
        notifyScreen();
        sendStatusReply(mp, cmd);
        break;

    case WG_CTRL_CMD_STATUS:
        sendStatusReply(mp, cmd);
        break;

    case WG_CTRL_CMD_SET_CONFIG: {
        const size_t expected = 1 + sizeof(WireGuardPersistedConfig);
        if (mp.decoded.payload.size < expected) {
            LOG_WARN("WireGuard: SET_CONFIG too short (%u < %u)",
                     (unsigned)mp.decoded.payload.size, (unsigned)expected);
            sendStatusReply(mp, cmd);
            break;
        }

        WireGuardPersistedConfig cfg;
        memcpy(&cfg, mp.decoded.payload.bytes + 1, sizeof(cfg));
        if (cfg.version != WG_CONFIG_VERSION) {
            LOG_WARN("WireGuard: SET_CONFIG bad version 0x%02x", cfg.version);
            sendStatusReply(mp, cmd);
            break;
        }

        // Tear down any running tunnel, persist new config, and bring
        // it back up if enabled.  Leaves the enable flag alone — the
        // caller must send ENABLE separately on first-time setup.
        deinitWireGuard();
        if (!wireGuardSaveConfig(&cfg)) {
            LOG_ERROR("WireGuard: SET_CONFIG save failed");
            sendStatusReply(mp, cmd);
            break;
        }
        LOG_INFO("WireGuard: SET_CONFIG persisted");
        if (wireGuardGetEnabled())
            initWireGuard();
        notifyScreen();
        sendStatusReply(mp, cmd);
        break;
    }

    case WG_CTRL_CMD_GET_CONFIG:
        sendGetConfigReply(mp);
        break;

    case WG_CTRL_CMD_CLEAR_CONFIG:
        LOG_INFO("WireGuard: CLEAR_CONFIG");
        deinitWireGuard();
        wireGuardClearConfig();
        notifyScreen();
        sendStatusReply(mp, cmd);
        break;

    default:
        LOG_WARN("WireGuard: unknown cmd 0x%02x", cmd);
        break;
    }

    return ProcessMessage::STOP;
}

void WireGuardControlModule::notifyScreen()
{
#if HAS_SCREEN
    UIFrameEvent e;
    e.action = UIFrameEvent::Action::REGENERATE_FRAMESET;
    notifyObservers(&e);
#endif
}

#if HAS_SCREEN

bool WireGuardControlModule::wantUIFrame()
{
    // The tunnel rides on top of WiFi — no point exposing the screen at all
    // if WiFi is off.  Otherwise show whenever a config is persisted, so the
    // on-screen menu can flip between enabled/disabled (hiding when disabled
    // would leave no way to re-enable from the device UI).
    if (!config.network.wifi_enabled)
        return false;
    WireGuardPersistedConfig cfg;
    return wireGuardLoadConfig(&cfg);
}

bool WireGuardControlModule::setEnabledFromUI(bool enabled)
{
    WireGuardPersistedConfig cfg;
    if (!wireGuardLoadConfig(&cfg))
        return false;

    // Enabling from the on-device menu implies "send my traffic through the
    // tunnel" — flip the default-route flag on so initWireGuard() installs it
    // as the system default route.  Disabling clears the flag so a future
    // enable from a stale state still does the right thing.
    if (enabled)
        cfg.flags |= WG_FLAG_DEFAULT_ROUTE;
    else
        cfg.flags &= ~WG_FLAG_DEFAULT_ROUTE;
    wireGuardSaveConfig(&cfg);

    wireGuardSetEnabled(enabled);
    notifyScreen();
    return true;
}

static void formatHandshakeAge(char *buf, size_t buflen, uint32_t secs)
{
    if (secs == 0xFFFFFFFFu) {
        snprintf(buf, buflen, "never");
        return;
    }
    if (secs < 60) {
        snprintf(buf, buflen, "%us ago", (unsigned)secs);
    } else if (secs < 3600) {
        snprintf(buf, buflen, "%um ago", (unsigned)(secs / 60));
    } else if (secs < 86400) {
        snprintf(buf, buflen, "%uh%um ago", (unsigned)(secs / 3600), (unsigned)((secs % 3600) / 60));
    } else {
        snprintf(buf, buflen, "%ud ago", (unsigned)(secs / 86400));
    }
}

void WireGuardControlModule::drawFrame(OLEDDisplay *display, OLEDDisplayUiState *state, int16_t x, int16_t y)
{
    WireGuardStatus st;
    wireGuardFillStatus(&st);

    display->setTextAlignment(TEXT_ALIGN_LEFT);
    display->setFont(FONT_SMALL);

    graphics::drawCommonHeader(display, x, y, "WireGuard");

    const int *rows = graphics::getTextPositions(display);
    int line = 1;
    char buf[32];

    const bool enabled = wireGuardGetEnabled();
    const bool tunnelUp = wireGuardIsUp();
    const char *tunnelState = !enabled ? "DISABLED" : (tunnelUp ? "UP" : "DOWN");
    snprintf(buf, sizeof(buf), "Tunnel: %s", tunnelState);
    display->drawString(x, rows[line++], buf);

    char age[24];
    formatHandshakeAge(age, sizeof(age), st.last_handshake_seconds_ago);
    snprintf(buf, sizeof(buf), "Handshake: %s", st.handshake_ok ? "OK" : "--");
    display->drawString(x, rows[line++], buf);

    snprintf(buf, sizeof(buf), "Last: %s", age);
    display->drawString(x, rows[line++], buf);

    if (st.tunnel_ip_v4[0] || st.tunnel_ip_v4[1] || st.tunnel_ip_v4[2] || st.tunnel_ip_v4[3]) {
        snprintf(buf, sizeof(buf), "IP: %u.%u.%u.%u",
                 st.tunnel_ip_v4[0], st.tunnel_ip_v4[1],
                 st.tunnel_ip_v4[2], st.tunnel_ip_v4[3]);
        display->drawString(x, rows[line++], buf);
    }
}

#endif // HAS_SCREEN

#endif // HAS_WIREGUARD
