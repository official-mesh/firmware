// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 The Official Mesh Admin

#include "configuration.h"

#if HAS_WIREGUARD

#include "WireGuardClient.h"

#include <IPAddress.h>
#include <Preferences.h>
#include <WiFi.h>
#include <esp_wireguard.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <lwip/dns.h>
#include <lwip/ip_addr.h>
#include <mbedtls/base64.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <wireguardif.h>

static const char *WG_NVS_NAMESPACE = "wg";
static const char *WG_NVS_KEY_CFG   = "cfg";
static const char *WG_NVS_KEY_EN    = "en";

// Backing storage for pointers held by esp_wireguard (it does not copy).
// Only one tunnel is ever active at a time.
static wireguard_ctx_t gCtx       = ESP_WIREGUARD_CONTEXT_DEFAULT();
static wireguard_config_t gCfg    = ESP_WIREGUARD_CONFIG_DEFAULT();
static char gPrivKeyB64[64];
static char gPeerKeyB64[64];
static char gPskB64[64];
static char gEndpointHost[65];
static char gAddressStr[16];
static char gNetmaskStr[16];
static char gAllowedIpStr[16];
static char gAllowedMaskStr[16];

static bool gActive        = false;
static bool gDefaultRouted = false;

static bool encodeBase64(const uint8_t *in, size_t len, char *out, size_t out_len)
{
    size_t written = 0;
    int rc = mbedtls_base64_encode((unsigned char *)out, out_len, &written, in, len);
    if (rc != 0)
        return false;
    if (written >= out_len)
        return false;
    out[written] = '\0';
    return true;
}

static void prefixToMask(uint8_t prefix, char *out, size_t out_len)
{
    if (prefix > 32)
        prefix = 32;
    uint32_t mask = prefix == 0 ? 0 : (0xFFFFFFFFu << (32 - prefix));
    snprintf(out, out_len, "%u.%u.%u.%u",
             (unsigned)((mask >> 24) & 0xFF),
             (unsigned)((mask >> 16) & 0xFF),
             (unsigned)((mask >> 8) & 0xFF),
             (unsigned)(mask & 0xFF));
}

static void ipToStr(const uint8_t ip[4], char *out, size_t out_len)
{
    snprintf(out, out_len, "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
}

static bool allZero(const uint8_t *p, size_t n)
{
    for (size_t i = 0; i < n; i++)
        if (p[i])
            return false;
    return true;
}

bool wireGuardLoadConfig(WireGuardPersistedConfig *out)
{
    if (!out)
        return false;
    Preferences prefs;
    if (!prefs.begin(WG_NVS_NAMESPACE, true))
        return false;
    size_t got = prefs.getBytesLength(WG_NVS_KEY_CFG);
    if (got != sizeof(WireGuardPersistedConfig)) {
        prefs.end();
        return false;
    }
    prefs.getBytes(WG_NVS_KEY_CFG, out, sizeof(WireGuardPersistedConfig));
    prefs.end();
    return out->version == WG_CONFIG_VERSION;
}

bool wireGuardSaveConfig(const WireGuardPersistedConfig *cfg)
{
    if (!cfg || cfg->version != WG_CONFIG_VERSION)
        return false;
    Preferences prefs;
    if (!prefs.begin(WG_NVS_NAMESPACE, false))
        return false;
    size_t written = prefs.putBytes(WG_NVS_KEY_CFG, cfg, sizeof(WireGuardPersistedConfig));
    prefs.end();
    return written == sizeof(WireGuardPersistedConfig);
}

void wireGuardClearConfig()
{
    Preferences prefs;
    if (prefs.begin(WG_NVS_NAMESPACE, false)) {
        prefs.remove(WG_NVS_KEY_CFG);
        prefs.remove(WG_NVS_KEY_EN);
        prefs.end();
    }
}

bool wireGuardGetEnabled()
{
    Preferences prefs;
    if (!prefs.begin(WG_NVS_NAMESPACE, true))
        return false;
    bool en = prefs.getBool(WG_NVS_KEY_EN, false);
    prefs.end();
    return en;
}

void wireGuardSetEnabled(bool enabled)
{
    Preferences prefs;
    if (prefs.begin(WG_NVS_NAMESPACE, false)) {
        prefs.putBool(WG_NVS_KEY_EN, enabled);
        prefs.end();
    }
    if (enabled) {
        // Only attempt bringup if WiFi already has an IP; otherwise the
        // WiFi event path will call initWireGuard() when connectivity arrives.
        if (WiFi.isConnected())
            initWireGuard();
    } else {
        deinitWireGuard();
    }
}

bool wireGuardIsUp()
{
    return gActive;
}

bool wireGuardHandshakeOk()
{
    if (!gActive)
        return false;
    return esp_wireguard_peer_is_up(&gCtx) == ESP_OK;
}

bool wireGuardConfigPresent()
{
    WireGuardPersistedConfig cfg;
    if (!wireGuardLoadConfig(&cfg))
        return false;
    if (allZero(cfg.private_key, 32))
        return false;
    if (allZero(cfg.peer_public_key, 32))
        return false;
    if (cfg.peer_endpoint_host[0] == '\0')
        return false;
    if (cfg.peer_endpoint_port == 0)
        return false;
    return true;
}

bool wireGuardRemoteIsOnTunnel(const IPAddress &remote)
{
    if (!gActive)
        return false;
    if (esp_wireguard_peer_is_up(&gCtx) != ESP_OK)
        return false;

    WireGuardPersistedConfig cfg;
    if (!wireGuardLoadConfig(&cfg))
        return false;

    uint8_t prefix = cfg.address_prefix == 0 ? 32 : cfg.address_prefix;
    if (prefix > 32)
        prefix = 32;
    uint32_t mask = prefix == 0 ? 0 : (0xFFFFFFFFu << (32 - prefix));

    uint32_t tunnel = ((uint32_t)cfg.address_v4[0] << 24) |
                      ((uint32_t)cfg.address_v4[1] << 16) |
                      ((uint32_t)cfg.address_v4[2] << 8)  |
                      ((uint32_t)cfg.address_v4[3]);
    uint32_t r      = ((uint32_t)remote[0] << 24) |
                      ((uint32_t)remote[1] << 16) |
                      ((uint32_t)remote[2] << 8)  |
                      ((uint32_t)remote[3]);
    return (tunnel & mask) == (r & mask);
}

void wireGuardFillStatus(WireGuardStatus *out)
{
    if (!out)
        return;
    memset(out, 0, sizeof(*out));
    out->version = WG_STATUS_VERSION;
    out->enabled = wireGuardGetEnabled() ? 1 : 0;
    out->last_handshake_seconds_ago = 0xFFFFFFFFu;

    if (gActive) {
        out->handshake_ok = (esp_wireguard_peer_is_up(&gCtx) == ESP_OK) ? 1 : 0;

        // Use wireguardif_latest_handshake() directly instead of
        // esp_wireguard_latest_handshake(): the latter gates on the result
        // being a positive epoch timestamp and returns ESP_FAIL when the
        // system clock hasn't been NTP-synced — so right after boot we'd
        // report "never" even with a working tunnel. The library's internal
        // formula is `last = handshake_s_since_boot + (time(NULL) - boot_s)`,
        // so `time(NULL) - last` cancels the unsynced clock and yields
        // seconds-since-handshake regardless of NTP state. Peer index is
        // always 0 because we register exactly one peer per tunnel.
        if (gCtx.netif) {
            time_t last = wireguardif_latest_handshake(gCtx.netif, 0);
            if (last != 0) {
                int64_t delta = (int64_t)time(NULL) - (int64_t)last;
                if (delta < 0) delta = 0;
                out->last_handshake_seconds_ago =
                    (uint64_t)delta > 0xFFFFFFFEu ? 0xFFFFFFFEu : (uint32_t)delta;
            }
        }

        WireGuardPersistedConfig cfg;
        if (wireGuardLoadConfig(&cfg))
            memcpy(out->tunnel_ip_v4, cfg.address_v4, 4);
    }
}

void initWireGuard()
{
    if (gActive) {
        LOG_DEBUG("WireGuard already active");
        return;
    }

    if (!wireGuardGetEnabled()) {
        LOG_DEBUG("WireGuard disabled");
        return;
    }

    WireGuardPersistedConfig cfg;
    if (!wireGuardLoadConfig(&cfg)) {
        LOG_WARN("WireGuard enabled but no valid config persisted");
        return;
    }

    if (allZero(cfg.private_key, 32) || allZero(cfg.peer_public_key, 32)) {
        LOG_WARN("WireGuard config missing keys");
        return;
    }
    if (allZero((const uint8_t *)cfg.peer_endpoint_host, 1)) {
        LOG_WARN("WireGuard config missing endpoint");
        return;
    }

    if (!encodeBase64(cfg.private_key, 32, gPrivKeyB64, sizeof(gPrivKeyB64))) {
        LOG_ERROR("WireGuard: failed to encode private key");
        return;
    }
    if (!encodeBase64(cfg.peer_public_key, 32, gPeerKeyB64, sizeof(gPeerKeyB64))) {
        LOG_ERROR("WireGuard: failed to encode peer public key");
        return;
    }
    const bool has_psk = (cfg.flags & WG_FLAG_PSK_PRESENT) && !allZero(cfg.preshared_key, 32);
    if (has_psk) {
        if (!encodeBase64(cfg.preshared_key, 32, gPskB64, sizeof(gPskB64))) {
            LOG_ERROR("WireGuard: failed to encode preshared key");
            return;
        }
    } else {
        gPskB64[0] = '\0';
    }

    strlcpy(gEndpointHost, cfg.peer_endpoint_host, sizeof(gEndpointHost));

    // Resolve hostname endpoints ourselves, then hand esp_wireguard a v4 literal.
    // The library's own dns_gethostbyname loop returns ESP_ERR_RETRY on first call
    // and never converges in practice (lwIP fires the resolution callback but the
    // next dns_gethostbyname keeps reporting ERR_INPROGRESS, so the connect path
    // re-queues a fresh query each retry).  Bypassing it entirely is the only
    // approach that has been observed to work.
    {
        ip_addr_t resolved;
        ip_addr_set_zero(&resolved);

        // Static so a late lwIP callback after timeout can't scribble on a freed
        // stack frame.  Only one tunnel is ever active at a time.
        static SemaphoreHandle_t gDnsSem = NULL;
        static ip_addr_t gDnsResult;
        if (!gDnsSem)
            gDnsSem = xSemaphoreCreateBinary();
        ip_addr_set_zero(&gDnsResult);
        // Drain any stale give from a prior timed-out lookup.
        xSemaphoreTake(gDnsSem, 0);

        auto cb = [](const char *name, const ip_addr_t *addr, void *arg) {
            if (addr)
                ip_addr_copy(gDnsResult, *addr);
            xSemaphoreGive(gDnsSem);
        };

        // Endpoint host and resolved IP are intentionally never logged here —
        // they are the user's WG peer and would be visible in serial / syslog.
        // The on-wire GET_CONFIG reply already redacts the same fields.
        err_t lerr = dns_gethostbyname(gEndpointHost, &resolved, cb, NULL);
        if (lerr == ERR_OK) {
            // Already cached — `resolved` filled in synchronously.
        } else if (lerr == ERR_INPROGRESS) {
            if (xSemaphoreTake(gDnsSem, pdMS_TO_TICKS(5000)) != pdTRUE) {
                LOG_ERROR("WireGuard: peer DNS resolution timed out");
                return;
            }
            ip_addr_copy(resolved, gDnsResult);
        } else {
            LOG_ERROR("WireGuard: peer DNS lookup failed (%d)", (int)lerr);
            return;
        }

        if (ip_addr_isany_val(resolved)) {
            LOG_ERROR("WireGuard: peer DNS returned no address");
            return;
        }

        char ip_str[40];
        ipaddr_ntoa_r(&resolved, ip_str, sizeof(ip_str));
        LOG_DEBUG("WireGuard: peer endpoint resolved");
        strlcpy(gEndpointHost, ip_str, sizeof(gEndpointHost));
    }

    ipToStr(cfg.address_v4, gAddressStr, sizeof(gAddressStr));
    prefixToMask(cfg.address_prefix == 0 ? 32 : cfg.address_prefix,
                 gNetmaskStr, sizeof(gNetmaskStr));
    ipToStr(cfg.allowed_ips_v4, gAllowedIpStr, sizeof(gAllowedIpStr));
    prefixToMask(cfg.allowed_ips_prefix, gAllowedMaskStr, sizeof(gAllowedMaskStr));

    gCfg = ESP_WIREGUARD_CONFIG_DEFAULT();
    gCfg.private_key          = gPrivKeyB64;
    gCfg.public_key           = gPeerKeyB64;
    gCfg.preshared_key        = has_psk ? gPskB64 : NULL;
    gCfg.endpoint             = gEndpointHost;
    gCfg.port                 = cfg.peer_endpoint_port;
    gCfg.address              = gAddressStr;
    gCfg.netmask              = gNetmaskStr;
    gCfg.persistent_keepalive = cfg.persistent_keepalive;

    gCtx = ESP_WIREGUARD_CONTEXT_DEFAULT();

    // Peer endpoint host/IP/port are deliberately omitted from this log; the
    // tunnel-side address is fine to surface for diagnostics.
    LOG_INFO("WireGuard: init (tunnel %s/%u, keepalive %us)",
             gAddressStr,
             (unsigned)(cfg.address_prefix == 0 ? 32 : cfg.address_prefix),
             (unsigned)cfg.persistent_keepalive);

    esp_err_t rc = esp_wireguard_init(&gCfg, &gCtx);
    if (rc != ESP_OK) {
        LOG_ERROR("WireGuard: esp_wireguard_init failed (%d)", (int)rc);
        return;
    }

    // gCfg.endpoint now points at an IPv4 literal (resolved above), so the
    // library's internal dns_gethostbyname returns ERR_OK on the first try.
    rc = esp_wireguard_connect(&gCtx);
    if (rc != ESP_OK) {
        LOG_ERROR("WireGuard: esp_wireguard_connect failed (%d)", (int)rc);
        esp_wireguard_disconnect(&gCtx);
        return;
    }

    rc = esp_wireguard_add_allowed_ip(&gCtx, gAllowedIpStr, gAllowedMaskStr);
    if (rc != ESP_OK) {
        LOG_WARN("WireGuard: add_allowed_ip %s/%s failed (%d)",
                 gAllowedIpStr, gAllowedMaskStr, (int)rc);
    }

    if (cfg.flags & WG_FLAG_DEFAULT_ROUTE) {
        rc = esp_wireguard_set_default(&gCtx);
        if (rc == ESP_OK) {
            gDefaultRouted = true;
            LOG_INFO("WireGuard: installed as default route");
        } else {
            LOG_WARN("WireGuard: set_default failed (%d)", (int)rc);
        }
    }

    gActive = true;
    LOG_INFO("WireGuard: tunnel up, handshake pending");
}

void deinitWireGuard()
{
    if (!gActive)
        return;

    LOG_INFO("WireGuard: tearing down tunnel");

    if (gDefaultRouted) {
        esp_err_t rc = esp_wireguard_restore_default(&gCtx);
        if (rc != ESP_OK) {
            LOG_WARN("WireGuard: restore_default failed (%d)", (int)rc);
        }
        gDefaultRouted = false;
    }

    esp_err_t rc = esp_wireguard_disconnect(&gCtx);
    if (rc != ESP_OK) {
        LOG_WARN("WireGuard: disconnect failed (%d)", (int)rc);
    }

    gActive = false;
}

#endif // HAS_WIREGUARD
