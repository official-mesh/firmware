#include "configuration.h"
#if HAS_WIFI
#include "NodeDB.h"
#include "RTC.h"
#include "concurrency/Periodic.h"
#include "mesh/wifi/WiFiAPClient.h"

#include "main.h"
#include "mesh/api/WiFiServerAPI.h"
#include "target_specific.h"
#include <WiFi.h>

#if HAS_ETHERNET && defined(USE_WS5500)
#include <ETHClass2.h>
#define ETH ETH2
#endif // HAS_ETHERNET

#include <WiFiUdp.h>
#ifdef ARCH_ESP32
#if !MESHTASTIC_EXCLUDE_WEBSERVER
#include "mesh/http/WebServer.h"
#endif
#include "MultiWifi.h"
#include <ESPmDNS.h>
#include <esp_wifi.h>
static void WiFiEvent(WiFiEvent_t event);
#elif defined(ARCH_RP2040)
#include <SimpleMDNS.h>
#endif

#if HAS_WIREGUARD
#include "mesh/wifi/WireGuardClient.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <vector>
#endif

#ifndef DISABLE_NTP
#include "Throttle.h"
#include <NTPClient.h>
#endif

using namespace concurrency;

// NTP
WiFiUDP ntpUDP;

#ifndef DISABLE_NTP
NTPClient timeClient(ntpUDP, config.network.ntp_server);
#endif

uint8_t wifiDisconnectReason = 0;

// Stores our hostname
char ourHost[16];

// To replace blocking wifi connect delay with a non-blocking sleep
static unsigned long wifiReconnectStartMillis = 0;
static bool wifiReconnectPending = false;

#ifdef ARCH_ESP32
// Multi-network fallback state
static int wifiNetworkTryIdx = 0;
static unsigned long wifiNetworkTryStart = 0;
#define WIFI_CONNECT_TIMEOUT_MS 15000

// Trust state for the current association. Default-deny: starts false, set
// true only when we're connecting to a configured slot, set false again on
// disconnect or when beginWifiForOpenScan() issues a connect against a
// scan-discovered open AP. The TCP API filter at ServerAPI.cpp keys off
// !wifiCurrentNetworkTrusted() — false means clients must arrive via the
// WireGuard tunnel subnet.
static bool gCurrentNetworkTrusted = false;

#if HAS_WIREGUARD
// Open-fallback state. Counts how many times the slot rotation has wrapped
// without a successful association. After 2 wraps with no GOT_IP we attempt
// a scan + open-AP join (if user opted in and WG is configured).
static int wifiOpenFallbackPasses = 0;
static bool wifiTryOpenFallback = false;
static int wifiPrevTryIdx = 0;

// BSSIDs that failed the WG-handshake watchdog this session.  Cleared on
// reboot.  16 entries cap, FIFO eviction.
static std::vector<std::array<uint8_t, 6>> wifiOpenDenyList;
static constexpr size_t WIFI_OPEN_DENYLIST_MAX = 16;

// Most-recent open-AP we associated to, for watchdog deny-listing on failure.
static std::array<uint8_t, 6> gCurrentOpenBssid = {0, 0, 0, 0, 0, 0};
static unsigned long gOpenAssocAtMillis = 0;
static constexpr unsigned long WIFI_OPEN_HANDSHAKE_DEADLINE_MS = 25000;
static bool gOpenWatchdogArmed = false;
#endif // HAS_WIREGUARD
#endif // ARCH_ESP32

bool APStartupComplete = 0;
// Trusted-only services (mDNS/web/syslog/NTP/UDP-multicast) are gated behind
// this latch so that an untrusted bringup doesn't permanently mark them as
// "started" and a later trusted reconnect can still initialize them.
static bool APStartupCompleteTrusted = 0;

unsigned long lastrun_ntp = 0;

bool needReconnect = true;   // If we create our reconnector, run it once at the beginning
bool isReconnecting = false; // If we are currently reconnecting

WiFiUDP syslogClient;
meshtastic::Syslog syslog(syslogClient);

Periodic *wifiReconnect;

#ifdef USE_WS5500
// Startup Ethernet
bool initEthernet()
{
    if ((config.network.eth_enabled) && (ETH.begin(ETH_PHY_W5500, 1, ETH_CS_PIN, ETH_INT_PIN, ETH_RST_PIN, SPI3_HOST,
                                                   ETH_SCLK_PIN, ETH_MISO_PIN, ETH_MOSI_PIN))) {
        WiFi.onEvent(WiFiEvent);
#if !MESHTASTIC_EXCLUDE_WEBSERVER
        createSSLCert(); // For WebServer
#endif
        return true;
    }

    return false;
}
#endif

static void onNetworkConnected()
{
    // The TCP API server is started unconditionally — its accept-time filter
    // (see ServerAPI.cpp) handles the untrusted-network case by dropping any
    // client that isn't on the WG tunnel subnet.
    if (!APStartupComplete) {
        LOG_INFO("Start core network services");
#if !MESHTASTIC_EXCLUDE_SOCKETAPI
        if (config.display.displaymode != meshtastic_Config_DisplayConfig_DisplayMode_COLOR) {
            initApiServer();
        }
#endif
        APStartupComplete = true;
    }

    // Lockdown gate: services that listen for or originate device-identifying
    // traffic on the local LAN are only started for trusted (configured)
    // associations. On a scan-discovered open AP they stay disabled; the only
    // way to reach the device's API is via the WG tunnel.
    bool trusted = wifiCurrentNetworkTrusted();
    if (trusted && !APStartupCompleteTrusted) {
        LOG_INFO("Start trusted-network services");

        // start mdns
        if (!MDNS.begin("OfficialMesh")) {
            LOG_ERROR("Error setting up mDNS responder!");
        } else {
            LOG_INFO("mDNS Host: OfficialMesh.local");
            MDNS.addService("meshtastic", "tcp", SERVER_API_DEFAULT_PORT);
// ESPmDNS (ESP32) and SimpleMDNS (RP2040) have slightly different APIs for adding TXT records
#ifdef ARCH_ESP32
            MDNS.addServiceTxt("meshtastic", "tcp", "shortname", String(owner.short_name));
            MDNS.addServiceTxt("meshtastic", "tcp", "id", String(nodeDB->getNodeId().c_str()));
            MDNS.addServiceTxt("meshtastic", "tcp", "pio_env", optstr(APP_ENV));
            // ESP32 prints obtained IP address in WiFiEvent
#elif defined(ARCH_RP2040)
            MDNS.addServiceTxt("meshtastic", "shortname", owner.short_name);
            MDNS.addServiceTxt("meshtastic", "id", nodeDB->getNodeId().c_str());
            MDNS.addServiceTxt("meshtastic", "pio_env", optstr(APP_ENV));
            LOG_INFO("Obtained IP address: %s", WiFi.localIP().toString().c_str());
#endif
        }

#ifndef DISABLE_NTP
        LOG_INFO("Start NTP time client");
        timeClient.begin();
        timeClient.setUpdateInterval(60 * 60); // Update once an hour
#endif

        if (config.network.rsyslog_server[0]) {
            LOG_INFO("Start Syslog client");
            // Defaults
            int serverPort = 514;
            const char *serverAddr = config.network.rsyslog_server;
            String server = String(serverAddr);
            int delimIndex = server.indexOf(':');
            if (delimIndex > 0) {
                String port = server.substring(delimIndex + 1, server.length());
                server[delimIndex] = 0;
                serverPort = port.toInt();
                serverAddr = server.c_str();
            }
            syslog.server(serverAddr, serverPort);
            syslog.deviceHostname(getDeviceName());
            syslog.appName("Official Mesh");
            syslog.defaultPriority(LOGLEVEL_USER);
            syslog.enable();
        }

#if defined(ARCH_ESP32) && !MESHTASTIC_EXCLUDE_WEBSERVER
        if (config.display.displaymode != meshtastic_Config_DisplayConfig_DisplayMode_COLOR) {
            initWebServer();
        }
#endif
        APStartupCompleteTrusted = true;
    } else if (!trusted) {
        LOG_INFO("Untrusted network: mDNS/HTTP/NTP/syslog/UDP-multicast suppressed");
    }

#if HAS_WIREGUARD
    // Bring the WireGuard tunnel up every time the network comes back.
    // initWireGuard() is idempotent (no-op if already active), and lives
    // outside the APStartupComplete guard so reconnect cycles restore it
    // after deinitWireGuard() on STA_DISCONNECTED / STA_LOST_IP.
    initWireGuard();
#endif

#if HAS_UDP_MULTICAST
    if (trusted && udpHandler &&
        config.network.enabled_protocols & meshtastic_Config_NetworkConfig_ProtocolFlags_UDP_BROADCAST) {
        udpHandler->start();
    }
#endif
}

// Helper used by reconnectWiFi() to start a connection attempt for the current
// wifiNetworkTryIdx slot.  On ESP32 only; single-network path on other platforms.
#ifdef ARCH_ESP32
static void beginWifiForSlot(int slotIdx)
{
    const char *ssid = (slotIdx == 0) ? config.network.wifi_ssid
                                      : multiWifi.getSsid(slotIdx - 1);
    const char *psk  = (slotIdx == 0) ? config.network.wifi_psk
                                      : multiWifi.getPsk(slotIdx - 1);
    if (!psk || !*psk)
        psk = nullptr;

    LOG_INFO("WiFi: trying slot %d/%d ssid='%s'", slotIdx + 1, multiWifi.totalCount(), ssid);
#ifdef CONFIG_IDF_TARGET_ESP32C3
    WiFi.mode(WIFI_MODE_NULL);
    WiFi.useStaticBuffers(true);
    WiFi.mode(WIFI_STA);
#endif
    gCurrentNetworkTrusted = true;
#if HAS_WIREGUARD
    gOpenWatchdogArmed = false;
#endif
    WiFi.begin(ssid, psk);
    wifiNetworkTryStart = millis();
}

#if HAS_WIREGUARD
// Pick the strongest open AP that isn't deny-listed and start a connection
// attempt against it. Marks the association as untrusted so the lockdown
// gates fire and the WG-handshake watchdog arms.
static bool beginWifiForOpenScan()
{
    LOG_INFO("WiFi: scanning for open fallback APs");
    int n = WiFi.scanNetworks(/*async=*/false, /*show_hidden=*/false);
    if (n <= 0) {
        LOG_INFO("WiFi: scan found no APs (n=%d)", n);
        WiFi.scanDelete();
        return false;
    }

    int bestIdx = -1;
    int32_t bestRssi = INT32_MIN;
    for (int i = 0; i < n; i++) {
        if (WiFi.encryptionType(i) != WIFI_AUTH_OPEN)
            continue;
        const uint8_t *bssid = WiFi.BSSID(i);
        if (!bssid)
            continue;
        bool denied = false;
        for (const auto &b : wifiOpenDenyList) {
            if (memcmp(b.data(), bssid, 6) == 0) {
                denied = true;
                break;
            }
        }
        if (denied)
            continue;
        int32_t r = WiFi.RSSI(i);
        if (r > bestRssi) {
            bestRssi = r;
            bestIdx = i;
        }
    }

    if (bestIdx < 0) {
        LOG_INFO("WiFi: no eligible open APs in scan (total=%d)", n);
        WiFi.scanDelete();
        return false;
    }

    String ssid = WiFi.SSID(bestIdx);
    const uint8_t *bssid = WiFi.BSSID(bestIdx);
    int32_t channel = WiFi.channel(bestIdx);
    LOG_INFO("WiFi: open fallback joining '%s' bssid=%02x:%02x:%02x:%02x:%02x:%02x rssi=%d ch=%d",
             ssid.c_str(), bssid[0], bssid[1], bssid[2], bssid[3], bssid[4], bssid[5],
             (int)bestRssi, (int)channel);

    memcpy(gCurrentOpenBssid.data(), bssid, 6);
    gCurrentNetworkTrusted = false;
    gOpenAssocAtMillis = millis();
    gOpenWatchdogArmed = true;

    WiFi.begin(ssid.c_str(), (const char *)nullptr, channel, bssid);
    wifiNetworkTryStart = millis();
    WiFi.scanDelete();
    return true;
}

static void wifiOpenDenyListAdd(const std::array<uint8_t, 6> &bssid)
{
    for (const auto &b : wifiOpenDenyList) {
        if (memcmp(b.data(), bssid.data(), 6) == 0)
            return;
    }
    if (wifiOpenDenyList.size() >= WIFI_OPEN_DENYLIST_MAX)
        wifiOpenDenyList.erase(wifiOpenDenyList.begin());
    wifiOpenDenyList.push_back(bssid);
}
#endif // HAS_WIREGUARD

bool wifiCurrentNetworkTrusted()
{
    return gCurrentNetworkTrusted;
}
#endif // ARCH_ESP32

#if HAS_WIFI && !defined(ARCH_ESP32)
// Non-ESP32 WiFi platforms don't have the open-fallback / trust state machine.
// Treat all associations as trusted so the gate is a no-op there.
bool wifiCurrentNetworkTrusted()
{
    return true;
}
#endif

static int32_t reconnectWiFi()
{
    const char *wifiName = config.network.wifi_ssid;
    const char *wifiPsw = config.network.wifi_psk;

    if (config.network.wifi_enabled && needReconnect) {

        if (!*wifiPsw) // Treat empty password as no password
            wifiPsw = NULL;

        needReconnect = false;
        isReconnecting = true;

        // Make sure we clear old connection credentials
#ifdef ARCH_ESP32
        WiFi.disconnect(false, true);
#elif defined(ARCH_RP2040)
        WiFi.disconnect(false);
#endif
        LOG_INFO("Reconnecting to WiFi access point %s", wifiName);

        // Start the non-blocking wait for 5 seconds
        wifiReconnectStartMillis = millis();
        wifiReconnectPending = true;
        // Do not attempt to connect yet, wait for the next invocation
        return 5000; // Schedule next check soon
    }

    // Check if we are ready to proceed with the WiFi connection after the 5s wait
    if (wifiReconnectPending) {
        if (millis() - wifiReconnectStartMillis >= 5000) {
            if (!WiFi.isConnected()) {
#ifdef ARCH_ESP32
#if HAS_WIREGUARD
                bool didOpenScan = false;
                if (wifiTryOpenFallback) {
                    didOpenScan = beginWifiForOpenScan();
                    if (!didOpenScan) {
                        // No eligible open APs — keep trying configured slots,
                        // but stay armed so we re-scan on the next failure.
                        beginWifiForSlot(wifiNetworkTryIdx);
                    }
                } else {
                    beginWifiForSlot(wifiNetworkTryIdx);
                }
#else
                beginWifiForSlot(wifiNetworkTryIdx);
#endif
#else
                WiFi.begin(wifiName, wifiPsw);
#endif
            }
            isReconnecting = false;
            wifiReconnectPending = false;
        } else {
            // Still waiting for 5s to elapse
            return 100; // Check again soon
        }
    }

#if defined(ARCH_ESP32) && HAS_WIREGUARD
    // WG-handshake watchdog for untrusted associations. If we're sitting on an
    // open AP and WG hasn't completed its handshake within the deadline, the
    // network is captive-portal-ish or otherwise not forwarding our UDP —
    // deny-list the BSSID and force a re-scan via the disconnect path.
    if (gOpenWatchdogArmed && WiFi.isConnected() && !gCurrentNetworkTrusted) {
        if (wireGuardHandshakeOk()) {
            LOG_INFO("WiFi: WG handshake OK over open AP, watchdog disarmed");
            gOpenWatchdogArmed = false;
        } else if (millis() - gOpenAssocAtMillis >= WIFI_OPEN_HANDSHAKE_DEADLINE_MS) {
            LOG_WARN("WiFi: WG handshake timed out on open AP, deny-listing BSSID");
            wifiOpenDenyListAdd(gCurrentOpenBssid);
            gOpenWatchdogArmed = false;
            wifiTryOpenFallback = true; // re-scan next attempt
            WiFi.disconnect(false, true);
            // The disconnect handler will re-arm reconnect.
        } else {
            return 1000; // poll
        }
    }
#endif

#ifndef DISABLE_NTP
    if (WiFi.isConnected() && (!Throttle::isWithinTimespanMs(lastrun_ntp, 43200000) || (lastrun_ntp == 0))) { // every 12 hours
        LOG_DEBUG("Update NTP time from %s", config.network.ntp_server);
        if (timeClient.update()) {
            LOG_DEBUG("NTP Request Success - Setting RTCQualityNTP if needed");

            struct timeval tv;
            tv.tv_sec = timeClient.getEpochTime();
            tv.tv_usec = 0;

            perhapsSetRTC(RTCQualityNTP, &tv);
            lastrun_ntp = millis();
        } else {
            LOG_DEBUG("NTP Update failed");
        }
    }
#endif

    if (config.network.wifi_enabled && !WiFi.isConnected()) {
#ifdef ARCH_RP2040 // (ESP32 handles this in WiFiEvent)
        needReconnect = APStartupComplete;
#endif
#ifdef ARCH_ESP32
        // Advance to the next network slot if the current one has timed out
        // and we have more than one network configured.
        if (!wifiReconnectPending && !isReconnecting && multiWifi.totalCount() > 1 &&
            millis() - wifiNetworkTryStart >= WIFI_CONNECT_TIMEOUT_MS) {
            wifiNetworkTryIdx = (wifiNetworkTryIdx + 1) % multiWifi.totalCount();
            WiFi.disconnect(false, true);
            beginWifiForSlot(wifiNetworkTryIdx);
        }
#endif
        return 1000; // check once per second
    } else {
#ifdef ARCH_RP2040
        onNetworkConnected(); // will only do anything once
#endif
        return 300000; // every 5 minutes
    }
}

bool isWifiAvailable()
{

    if (config.network.wifi_enabled && (config.network.wifi_ssid[0])) {
        return true;
#ifdef USE_WS5500
    } else if (config.network.eth_enabled) {
        return true;
#endif
#ifndef ARCH_PORTDUINO
    } else if (WiFi.status() == WL_CONNECTED) {
        // it's likely we have wifi now, but user intends to turn it off in config!
        return true;
#endif
    } else {
        return false;
    }
}

// Disable WiFi
void deinitWifi()
{
    LOG_INFO("WiFi deinit");

    if (isWifiAvailable()) {
#ifdef ARCH_ESP32
        WiFi.disconnect(true, false);
#elif defined(ARCH_RP2040)
        WiFi.disconnect(true);
#endif
        WiFi.mode(WIFI_OFF);
        LOG_INFO("WiFi Turned Off");
        // WiFi.printDiag(Serial);
    }
}

// Startup WiFi
bool initWifi()
{
    if (config.network.wifi_enabled && config.network.wifi_ssid[0]) {

        const char *wifiName = config.network.wifi_ssid;
        const char *wifiPsw = config.network.wifi_psk;

#ifndef ARCH_RP2040
#if !MESHTASTIC_EXCLUDE_WEBSERVER
        createSSLCert(); // For WebServer
#endif
        WiFi.persistent(false); // Disable flash storage for WiFi credentials
#endif
        if (!*wifiPsw) // Treat empty password as no password
            wifiPsw = NULL;

        if (*wifiName) {
            uint8_t dmac[6];
            getMacAddr(dmac);
            snprintf(ourHost, sizeof(ourHost), "OfficialMesh-%02x%02x", dmac[4], dmac[5]);

            WiFi.mode(WIFI_STA);
            WiFi.setHostname(ourHost);

            if (config.network.address_mode == meshtastic_Config_NetworkConfig_AddressMode_STATIC &&
                config.network.ipv4_config.ip != 0) {
#ifdef ARCH_ESP32
                WiFi.config(config.network.ipv4_config.ip, config.network.ipv4_config.gateway, config.network.ipv4_config.subnet,
                            config.network.ipv4_config.dns);
#elif defined(ARCH_RP2040)
                WiFi.config(config.network.ipv4_config.ip, config.network.ipv4_config.dns, config.network.ipv4_config.gateway,
                            config.network.ipv4_config.subnet);
#endif
            }
#ifdef ARCH_ESP32
            WiFi.onEvent(WiFiEvent);
            WiFi.setAutoReconnect(true);
            WiFi.setSleep(false);

            // This is needed to improve performance.
            esp_wifi_set_ps(WIFI_PS_NONE); // Disable radio power saving

            WiFi.onEvent(
                [](WiFiEvent_t event, WiFiEventInfo_t info) {
                    LOG_WARN("WiFi lost connection. Reason: %d", info.wifi_sta_disconnected.reason);

                    /*
                        If we are disconnected from the AP for some reason,
                        save the error code.

                        For a reference to the codes:
                            https://docs.espressif.com/projects/esp-idf/en/latest/esp32/api-guides/wifi.html#wi-fi-reason-code
                    */
                    wifiDisconnectReason = info.wifi_sta_disconnected.reason;
                },
                WiFiEvent_t::ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
#endif
#ifdef ARCH_ESP32
            multiWifi.load();
#endif
            LOG_DEBUG("JOINING WIFI soon: ssid=%s", wifiName);
            wifiReconnect = new Periodic("WifiConnect", reconnectWiFi);
        }
        return true;
    } else {
        LOG_INFO("Not using WIFI");
        return false;
    }
}

#ifdef ARCH_ESP32
#if ESP_ARDUINO_VERSION <= ESP_ARDUINO_VERSION_VAL(3, 0, 0)
// Most of the next 12 lines of code are adapted from espressif/arduino-esp32
// Licensed under the GNU Lesser General Public License v2.1
// https://github.com/espressif/arduino-esp32/blob/1f038677eb2eaf5e9ca6b6074486803c15468bed/libraries/WiFi/src/WiFiSTA.cpp#L755
esp_netif_t *get_esp_interface_netif(esp_interface_t interface);
IPv6Address GlobalIPv6()
{
    esp_ip6_addr_t addr;
    if (WiFiGenericClass::getMode() == WIFI_MODE_NULL) {
        return IPv6Address();
    }
    if (esp_netif_get_ip6_global(get_esp_interface_netif(ESP_IF_WIFI_STA), &addr)) {
        return IPv6Address();
    }
    return IPv6Address(addr.addr);
}
#endif
// Called by the Espressif SDK to
static void WiFiEvent(WiFiEvent_t event)
{
    LOG_DEBUG("Network-Event %d: ", event);

    switch (event) {
    case ARDUINO_EVENT_WIFI_READY:
        LOG_INFO("WiFi interface ready");
        break;
    case ARDUINO_EVENT_WIFI_SCAN_DONE:
        LOG_INFO("Completed scan for access points");
        break;
    case ARDUINO_EVENT_WIFI_STA_START:
        LOG_INFO("WiFi station started");
        break;
    case ARDUINO_EVENT_WIFI_STA_STOP:
        LOG_INFO("WiFi station stopped");
        syslog.disable();
        break;
    case ARDUINO_EVENT_WIFI_STA_CONNECTED:
        LOG_INFO("Connected to access point");
        if (config.network.ipv6_enabled) {
#if ESP_ARDUINO_VERSION >= ESP_ARDUINO_VERSION_VAL(3, 0, 0)
            if (!WiFi.enableIPv6()) {
                LOG_WARN("Failed to enable IPv6");
            }
#else
            if (!WiFi.enableIpV6()) {
                LOG_WARN("Failed to enable IPv6");
            }
#endif
        }
#ifdef WIFI_LED
        digitalWrite(WIFI_LED, HIGH);
#endif
        break;
    case ARDUINO_EVENT_WIFI_STA_DISCONNECTED:
        LOG_INFO("Disconnected from WiFi access point");
#ifdef WIFI_LED
        digitalWrite(WIFI_LED, LOW);
#endif
#if HAS_UDP_MULTICAST
        if (udpHandler) {
            udpHandler->stop();
        }
#endif
#if HAS_WIREGUARD
        deinitWireGuard();
        // Default-deny: clear trust so the TCP API filter rejects any
        // already-accepted client until the next association completes.
        gCurrentNetworkTrusted = false;
        gOpenWatchdogArmed = false;
        // Track failed association attempts to arm open-AP fallback below.
        wifiOpenFallbackPasses++;
#endif
        if (!isReconnecting) {
            WiFi.disconnect(false, true);
            syslog.disable();
            // Advance to the next configured network so a missing/failing AP
            // doesn't pin us to slot 0. The disconnect event fires within a
            // few seconds of NO_AP_FOUND, well before the 15s rotation
            // timeout in reconnectWiFi() could ever run.
            if (multiWifi.totalCount() > 1)
                wifiNetworkTryIdx = (wifiNetworkTryIdx + 1) % multiWifi.totalCount();
#if HAS_WIREGUARD
            // After 2x the slot count of consecutive failed associations, fall
            // back to scanning for an open AP — but only if the user opted in
            // and a usable WG config (with default-route flag) is in place.
            int failThreshold = std::max(2, multiWifi.totalCount() * 2);
            if (wifiOpenFallbackPasses >= failThreshold &&
                multiWifi.openFallbackEnabled() &&
                wireGuardGetEnabled() &&
                wireGuardConfigPresent()) {
                WireGuardPersistedConfig wgcfg;
                if (wireGuardLoadConfig(&wgcfg) && (wgcfg.flags & WG_FLAG_DEFAULT_ROUTE)) {
                    LOG_INFO("WiFi: %d failed associations, arming open fallback",
                             wifiOpenFallbackPasses);
                    wifiTryOpenFallback = true;
                } else {
                    LOG_DEBUG("WiFi: open fallback gated off (WG default-route not set)");
                }
            }
#endif
            needReconnect = true;
            wifiReconnect->setIntervalFromNow(1000);
        }
        break;
    case ARDUINO_EVENT_WIFI_STA_AUTHMODE_CHANGE:
        LOG_INFO("Authentication mode of access point has changed");
        break;
    case ARDUINO_EVENT_WIFI_STA_GOT_IP:
        LOG_INFO("Obtained IP address: %s", WiFi.localIP().toString().c_str());
#if HAS_WIREGUARD
        // We associated successfully — clear the failed-pass counter regardless
        // of whether this was a configured slot or an open-fallback association.
        wifiOpenFallbackPasses = 0;
        wifiTryOpenFallback = false;
#endif
        onNetworkConnected();
        break;
    case ARDUINO_EVENT_WIFI_STA_GOT_IP6:
#if ESP_ARDUINO_VERSION >= ESP_ARDUINO_VERSION_VAL(3, 0, 0)
        LOG_INFO("Obtained Local IP6 address: %s", WiFi.linkLocalIPv6().toString().c_str());
        LOG_INFO("Obtained GlobalIP6 address: %s", WiFi.globalIPv6().toString().c_str());
#else
        LOG_INFO("Obtained Local IP6 address: %s", WiFi.localIPv6().toString().c_str());
        LOG_INFO("Obtained GlobalIP6 address: %s", GlobalIPv6().toString().c_str());
#endif
        break;
    case ARDUINO_EVENT_WIFI_STA_LOST_IP:
        LOG_INFO("Lost IP address and IP address is reset to 0");
#if HAS_UDP_MULTICAST
        if (udpHandler) {
            udpHandler->stop();
        }
#endif
#if HAS_WIREGUARD
        deinitWireGuard();
        // Default-deny: same lockdown as STA_DISCONNECTED above — losing the
        // IP means any TCP API client that survived must hit the WG filter.
        gCurrentNetworkTrusted = false;
        gOpenWatchdogArmed = false;
#endif
        if (!isReconnecting) {
            WiFi.disconnect(false, true);
            syslog.disable();
            if (multiWifi.totalCount() > 1)
                wifiNetworkTryIdx = (wifiNetworkTryIdx + 1) % multiWifi.totalCount();
            needReconnect = true;
            wifiReconnect->setIntervalFromNow(1000);
        }
        break;
    case ARDUINO_EVENT_WPS_ER_SUCCESS:
        LOG_INFO("WiFi Protected Setup (WPS): succeeded in enrollee mode");
        break;
    case ARDUINO_EVENT_WPS_ER_FAILED:
        LOG_INFO("WiFi Protected Setup (WPS): failed in enrollee mode");
        break;
    case ARDUINO_EVENT_WPS_ER_TIMEOUT:
        LOG_INFO("WiFi Protected Setup (WPS): timeout in enrollee mode");
        break;
    case ARDUINO_EVENT_WPS_ER_PIN:
        LOG_INFO("WiFi Protected Setup (WPS): pin code in enrollee mode");
        break;
    case ARDUINO_EVENT_WPS_ER_PBC_OVERLAP:
        LOG_INFO("WiFi Protected Setup (WPS): push button overlap in enrollee mode");
        break;
    case ARDUINO_EVENT_WIFI_AP_START:
        LOG_INFO("WiFi access point started");
#ifdef WIFI_LED
        digitalWrite(WIFI_LED, HIGH);
#endif
        break;
    case ARDUINO_EVENT_WIFI_AP_STOP:
        LOG_INFO("WiFi access point stopped");
#ifdef WIFI_LED
        digitalWrite(WIFI_LED, LOW);
#endif
        break;
    case ARDUINO_EVENT_WIFI_AP_STACONNECTED:
        LOG_INFO("Client connected");
        break;
    case ARDUINO_EVENT_WIFI_AP_STADISCONNECTED:
        LOG_INFO("Client disconnected");
        break;
    case ARDUINO_EVENT_WIFI_AP_STAIPASSIGNED:
        LOG_INFO("Assigned IP address to client");
        break;
    case ARDUINO_EVENT_WIFI_AP_PROBEREQRECVED:
        LOG_INFO("Received probe request");
        break;
    case ARDUINO_EVENT_WIFI_AP_GOT_IP6:
        LOG_INFO("IPv6 is preferred");
        break;
    case ARDUINO_EVENT_WIFI_FTM_REPORT:
        LOG_INFO("Fast Transition Management report");
        break;
    case ARDUINO_EVENT_ETH_START:
        LOG_INFO("Ethernet started");
        break;
    case ARDUINO_EVENT_ETH_STOP:
        syslog.disable();
        LOG_INFO("Ethernet stopped");
        break;
    case ARDUINO_EVENT_ETH_CONNECTED:
        LOG_INFO("Ethernet connected");
        break;
    case ARDUINO_EVENT_ETH_DISCONNECTED:
        syslog.disable();
        LOG_INFO("Ethernet disconnected");
        break;
    case ARDUINO_EVENT_ETH_GOT_IP:
#ifdef USE_WS5500
        LOG_INFO("Obtained IP address: %s, %u Mbps, %s", ETH.localIP().toString().c_str(), ETH.linkSpeed(),
                 ETH.fullDuplex() ? "FULL_DUPLEX" : "HALF_DUPLEX");
        onNetworkConnected();
#endif
        break;
    case ARDUINO_EVENT_ETH_GOT_IP6:
#ifdef USE_WS5500
#if ESP_ARDUINO_VERSION >= ESP_ARDUINO_VERSION_VAL(3, 0, 0)
        LOG_INFO("Obtained Local IP6 address: %s", ETH.linkLocalIPv6().toString().c_str());
        LOG_INFO("Obtained GlobalIP6 address: %s", ETH.globalIPv6().toString().c_str());
#else
        LOG_INFO("Obtained IP6 address: %s", ETH.localIPv6().toString().c_str());
#endif
#endif
        break;
    case ARDUINO_EVENT_SC_SCAN_DONE:
        LOG_INFO("SmartConfig: Scan done");
        break;
    case ARDUINO_EVENT_SC_FOUND_CHANNEL:
        LOG_INFO("SmartConfig: Found channel");
        break;
    case ARDUINO_EVENT_SC_GOT_SSID_PSWD:
        LOG_INFO("SmartConfig: Got SSID and password");
        break;
    case ARDUINO_EVENT_SC_SEND_ACK_DONE:
        LOG_INFO("SmartConfig: Send ACK done");
        break;
    case ARDUINO_EVENT_PROV_INIT:
        LOG_INFO("Provision Init");
        break;
    case ARDUINO_EVENT_PROV_DEINIT:
        LOG_INFO("Provision Stopped");
        break;
    case ARDUINO_EVENT_PROV_START:
        LOG_INFO("Provision Started");
        break;
    case ARDUINO_EVENT_PROV_END:
        LOG_INFO("Provision End");
        break;
    case ARDUINO_EVENT_PROV_CRED_RECV:
        LOG_INFO("Provision Credentials received");
        break;
    case ARDUINO_EVENT_PROV_CRED_FAIL:
        LOG_INFO("Provision Credentials failed");
        break;
    case ARDUINO_EVENT_PROV_CRED_SUCCESS:
        LOG_INFO("Provision Credentials success");
        break;
    default:
        break;
    }
}
#endif

uint8_t getWifiDisconnectReason()
{
    return wifiDisconnectReason;
}
#endif // HAS_WIFI
