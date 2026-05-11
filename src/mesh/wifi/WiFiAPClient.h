#pragma once

#include "concurrency/Periodic.h"
#include "configuration.h"
#include <Arduino.h>
#include <functional>

#if HAS_WIFI && !defined(ARCH_PORTDUINO)
#include <WiFi.h>
#endif

#if HAS_ETHERNET && defined(USE_WS5500)
#include <ETHClass2.h>
#define ETH ETH2
#endif // HAS_ETHERNET

extern bool needReconnect;
extern concurrency::Periodic *wifiReconnect;

/// @return true if wifi is now in use
bool initWifi();

void deinitWifi();

bool isWifiAvailable();

uint8_t getWifiDisconnectReason();

#if HAS_WIFI
// True for: configured-slot associations, the not-yet-associated state, and
// non-WiFi platforms. False only after the open-fallback path has issued a
// WiFi.begin() against a scan-discovered open AP. Used by the TCP API and
// onNetworkConnected() to gate listening-side exposure on untrusted LANs.
bool wifiCurrentNetworkTrusted();
#endif

#ifdef USE_WS5500
// Startup Ethernet
bool initEthernet();
#endif