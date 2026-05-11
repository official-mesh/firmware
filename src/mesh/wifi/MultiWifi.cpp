// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 The Official Mesh Admin

#include "configuration.h"
#ifdef ARCH_ESP32

#include "MultiWifi.h"
#include <Preferences.h>
#include <string.h>

MultiWifiManager multiWifi;

static const char *NVS_NS = "wifi_nets";

void MultiWifiManager::load()
{
    Preferences prefs;
    prefs.begin(NVS_NS, /*readOnly=*/true);
    _count = (int)prefs.getUChar("count", 0);
    if (_count > MULTI_WIFI_MAX_EXTRA)
        _count = MULTI_WIFI_MAX_EXTRA;

    char key[8];
    for (int i = 0; i < _count; i++) {
        snprintf(key, sizeof(key), "ssid%d", i);
        prefs.getString(key, _extras[i].ssid, sizeof(_extras[i].ssid));
        snprintf(key, sizeof(key), "psk%d", i);
        prefs.getString(key, _extras[i].psk, sizeof(_extras[i].psk));
    }
    _openFallback = prefs.getBool("ofb", false);
    prefs.end();
}

void MultiWifiManager::setOpenFallbackEnabled(bool enabled)
{
    if (_openFallback == enabled)
        return;
    _openFallback = enabled;
    Preferences prefs;
    if (prefs.begin(NVS_NS, /*readOnly=*/false)) {
        prefs.putBool("ofb", enabled);
        prefs.end();
    }
}

void MultiWifiManager::save()
{
    Preferences prefs;
    prefs.begin(NVS_NS, /*readOnly=*/false);
    prefs.putUChar("count", (uint8_t)_count);

    char key[8];
    for (int i = 0; i < MULTI_WIFI_MAX_EXTRA; i++) {
        snprintf(key, sizeof(key), "ssid%d", i);
        if (i < _count)
            prefs.putString(key, _extras[i].ssid);
        else
            prefs.remove(key);

        snprintf(key, sizeof(key), "psk%d", i);
        if (i < _count)
            prefs.putString(key, _extras[i].psk);
        else
            prefs.remove(key);
    }
    prefs.end();
}

int MultiWifiManager::addExtra(const char *ssid, const char *psk)
{
    if (_count >= MULTI_WIFI_MAX_EXTRA)
        return -1;

    strncpy(_extras[_count].ssid, ssid, sizeof(_extras[_count].ssid) - 1);
    _extras[_count].ssid[sizeof(_extras[_count].ssid) - 1] = '\0';
    strncpy(_extras[_count].psk, psk ? psk : "", sizeof(_extras[_count].psk) - 1);
    _extras[_count].psk[sizeof(_extras[_count].psk) - 1] = '\0';

    int slotIdx = ++_count; // 1-based
    save();
    return slotIdx;
}

void MultiWifiManager::removeExtra(int slotIdx)
{
    int i = slotIdx - 1; // convert to 0-based
    if (i < 0 || i >= _count)
        return;

    // Compact: shift entries after i down by one
    for (int j = i; j < _count - 1; j++)
        _extras[j] = _extras[j + 1];

    memset(&_extras[_count - 1], 0, sizeof(WifiNetworkEntry));
    _count--;
    save();
}

void MultiWifiManager::clearAll()
{
    memset(_extras, 0, sizeof(_extras));
    _count = 0;
    save();
}

const char *MultiWifiManager::getSsid(int extraIdx) const
{
    if (extraIdx < 0 || extraIdx >= _count)
        return "";
    return _extras[extraIdx].ssid;
}

const char *MultiWifiManager::getPsk(int extraIdx) const
{
    if (extraIdx < 0 || extraIdx >= _count)
        return "";
    return _extras[extraIdx].psk;
}

#endif // ARCH_ESP32
