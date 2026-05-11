// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 The Official Mesh Admin

#pragma once
#include "configuration.h"

#if HAS_WIREGUARD

#include <stdint.h>

#define WG_CONFIG_VERSION 0x01
#define WG_STATUS_VERSION 0x01

#define WG_FLAG_DEFAULT_ROUTE (1 << 0)
#define WG_FLAG_PSK_PRESENT   (1 << 1)

#pragma pack(push, 1)
struct WireGuardPersistedConfig {
    uint8_t  version;
    uint8_t  flags;
    uint8_t  private_key[32];
    uint8_t  peer_public_key[32];
    uint8_t  preshared_key[32];
    char     peer_endpoint_host[64];
    uint16_t peer_endpoint_port;
    uint8_t  address_v4[4];
    uint8_t  address_prefix;
    uint8_t  allowed_ips_v4[4];
    uint8_t  allowed_ips_prefix;
    uint16_t persistent_keepalive;
};
static_assert(sizeof(WireGuardPersistedConfig) == 176, "WG config blob size must be 176");

struct WireGuardStatus {
    uint8_t  version;
    uint8_t  enabled;
    uint8_t  handshake_ok;
    uint32_t last_handshake_seconds_ago;  // 0xFFFFFFFF = never
    uint32_t tx_bytes;                    // reserved, always 0 for now
    uint32_t rx_bytes;                    // reserved, always 0 for now
    uint8_t  tunnel_ip_v4[4];
};
static_assert(sizeof(WireGuardStatus) == 19, "WG status blob size must be 19");
#pragma pack(pop)

// WiFi lifecycle hooks — called from WiFiAPClient.
void initWireGuard();
void deinitWireGuard();

// Runtime queries.
bool wireGuardIsUp();
bool wireGuardHandshakeOk();

// True iff a usable peer endpoint and peer pubkey have been persisted.
// Cheap: reads NVS each call. Used by the open-WiFi fallback path to gate
// whether attempting an untrusted association is even worth trying.
bool wireGuardConfigPresent();

// True iff the supplied remote address falls within the persisted tunnel
// subnet AND the WG handshake is currently up. Used by the TCP API server
// to drop accepted clients that arrived via an untrusted WiFi LAN rather
// than via the WG netif.
class IPAddress;
bool wireGuardRemoteIsOnTunnel(const IPAddress &remote);

// Persistence / control surface for WireGuardControlModule.
// loadConfig returns false if no config has been persisted.
bool wireGuardLoadConfig(WireGuardPersistedConfig *out);
bool wireGuardSaveConfig(const WireGuardPersistedConfig *cfg);
void wireGuardClearConfig();
bool wireGuardGetEnabled();
void wireGuardSetEnabled(bool enabled);
void wireGuardFillStatus(WireGuardStatus *out);

#endif // HAS_WIREGUARD
