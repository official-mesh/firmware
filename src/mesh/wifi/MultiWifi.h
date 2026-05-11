// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 The Official Mesh Admin

#pragma once
#ifdef ARCH_ESP32

#define MULTI_WIFI_MAX_EXTRA 3

struct WifiNetworkEntry {
    char ssid[33];
    char psk[65];
};

class MultiWifiManager
{
  public:
    void load();
    void save();

    // Returns 1-based slot index (1–3), or -1 if all slots are full.
    int addExtra(const char *ssid, const char *psk);

    // slotIdx is 1-based (matches the index returned by addExtra / LIST reply).
    // Out-of-range or empty slots are silently ignored.
    void removeExtra(int slotIdx);

    void clearAll();

    // 0-based index into the extras array (not the slot number).
    const char *getSsid(int extraIdx) const;
    const char *getPsk(int extraIdx) const;

    int extraCount() const { return _count; }
    int totalCount() const { return 1 + _count; } // primary + extras

    // Opt-in for falling back to scan-discovered open networks when none of
    // the configured slots are reachable. Persisted in NVS, default false.
    // Only meaningful in conjunction with a configured WireGuard tunnel —
    // the WiFi side enforces a strict lockdown on untrusted associations.
    bool openFallbackEnabled() const { return _openFallback; }
    void setOpenFallbackEnabled(bool enabled);

  private:
    WifiNetworkEntry _extras[MULTI_WIFI_MAX_EXTRA];
    int _count = 0;
    bool _openFallback = false;
};

extern MultiWifiManager multiWifi;

#endif // ARCH_ESP32
