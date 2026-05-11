// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 The Official Mesh Admin

// Meshtastic-side cooperative hook for the mesh-dualboot selector.
// Mirror of the MeshCore-side hook. Compiled in only when MDB_DUALBOOT
// is defined.
//
// Behavior:
//   * If PRG (GPIO0) is held LOW for ~2 s at startup, hand control back
//     to the selector by setting the boot partition to factory and
//     rebooting.
//   * If the firmware boots and is reset within ~3 s, treat it as a
//     "double reset" and bounce to the selector. Backed by RTC slow
//     memory; cleared automatically after the window via a one-shot
//     FreeRTOS task.
#pragma once

#ifdef MDB_DUALBOOT

#include <Arduino.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <esp_system.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#if defined(MDB_NET_OTA_HEADLESS) || defined(MDB_NET_OTA_STA)
#include <nvs.h>
#include <nvs_flash.h>
#endif

#ifndef MDB_BUTTON_PIN
#define MDB_BUTTON_PIN 0
#endif

#ifndef MDB_BUTTON_HOLD_MS
#define MDB_BUTTON_HOLD_MS 2000
#endif

#ifndef MDB_DOUBLE_RESET_WINDOW_MS
#define MDB_DOUBLE_RESET_WINDOW_MS 3000
#endif

namespace mdb {

RTC_NOINIT_ATTR static uint32_t boot_marker;
static const uint32_t MARKER_PRESENT = 0xCAFEF00D;

static inline void return_to_selector(const char* reason) {
  Serial.printf("[mdb] returning to selector: %s\n", reason);
  const esp_partition_t* p = esp_partition_find_first(
      ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, nullptr);
  if (p) {
    esp_ota_set_boot_partition(p);
    delay(50);
    esp_restart();
  }
  Serial.println("[mdb] factory partition not found; staying here");
}

// Reboot directly into the other OTA slot, bypassing the selector menu.
// From Meshtastic this jumps to MeshCore (or vice versa) in one reboot.
// Returns false if the other slot can't be located; the caller stays running.
// On a corrupted target slot the bootloader's fallback handles recovery —
// it tries the other OTA slot, then factory (selector). Not bricked.
static inline bool boot_into_other_slot() {
  const esp_partition_t* running = esp_ota_get_running_partition();
  if (!running) return false;
  esp_partition_subtype_t other_subtype =
      (running->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_0)
          ? ESP_PARTITION_SUBTYPE_APP_OTA_1
          : ESP_PARTITION_SUBTYPE_APP_OTA_0;
  const esp_partition_t* p = esp_partition_find_first(
      ESP_PARTITION_TYPE_APP, other_subtype, nullptr);
  if (!p) {
    Serial.println("[mdb] other OTA slot not found; staying here");
    return false;
  }
  Serial.printf("[mdb] booting into other slot (%s)\n", p->label);
  if (esp_ota_set_boot_partition(p) != ESP_OK) return false;
  delay(50);
  esp_restart();
  return true;  // unreachable
}

inline void check_return_to_selector() {
  esp_reset_reason_t reason = esp_reset_reason();
  bool was_warm = (reason != ESP_RST_POWERON && reason != ESP_RST_BROWNOUT);
  if (was_warm && boot_marker == MARKER_PRESENT) {
    boot_marker = 0;
    return_to_selector("double-reset");
    return;
  }
  boot_marker = MARKER_PRESENT;

  pinMode(MDB_BUTTON_PIN, INPUT_PULLUP);
  if (digitalRead(MDB_BUTTON_PIN) == LOW) {
    uint32_t held_start = millis();
    while (digitalRead(MDB_BUTTON_PIN) == LOW) {
      if ((millis() - held_start) >= MDB_BUTTON_HOLD_MS) {
        boot_marker = 0;
        return_to_selector("PRG held");
        return;
      }
      delay(10);
    }
  }

  xTaskCreate(
    [](void*) {
      vTaskDelay(pdMS_TO_TICKS(MDB_DOUBLE_RESET_WINDOW_MS));
      boot_marker = 0;
      vTaskDelete(nullptr);
    },
    "mdb_marker", 2048, nullptr, 1, nullptr);
}

inline void clear_marker() { boot_marker = 0; }

// ── Net-OTA helpers ────────────────────────────────────────────────────
// Set/cleared by the firmware so the selector (running from `factory`
// after a deliberate reboot) brings up its WiFi+TCP listener and accepts
// an authenticated firmware push. Not present unless the device is
// built alongside a net-OTA-enabled selector.
//
// NVS layout shared with selector/src/net_ota/mdb_nvs_sel.{h,cpp}:
//   partition: "nvs_sel"   namespace: "mdb"
//   keys: nf_pending (u8), nf_timeout_s (u16), nf_ssid (str), nf_psk (str)
//
// On a non-net-OTA device the `nvs_sel` partition is raw-formatted
// (mdb_pref legacy layout) — these helpers would clobber the selection
// byte. Compile-time gating keeps them out unless the firmware build
// explicitly opts in.

#if defined(MDB_NET_OTA_HEADLESS) || defined(MDB_NET_OTA_STA)

namespace netota_internal {

// One-shot init of the nvs_sel partition. Idempotent across calls.
// Mirrors mdb_nvs_sel::ensure_inited on the selector side.
static inline bool ensure_nvs_sel_inited() {
  static bool inited = false;
  if (inited) return true;
  esp_err_t err = nvs_flash_init_partition("nvs_sel");
  if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    if (nvs_flash_erase_partition("nvs_sel") != ESP_OK) return false;
    err = nvs_flash_init_partition("nvs_sel");
  }
  if (err != ESP_OK) return false;
  inited = true;
  return true;
}

}  // namespace netota_internal

// Persist station-mode WiFi creds in nvs_sel without triggering a session.
// Exposed via the firmware's command channel (admin command, etc.) so an
// operator can configure the network once, then issue request_net_flash()
// any time later to open the listener window.
static inline bool set_net_flash_wifi(const char* ssid, const char* psk) {
  if (!netota_internal::ensure_nvs_sel_inited()) return false;
  nvs_handle_t h;
  if (nvs_open_from_partition("nvs_sel", "mdb", NVS_READWRITE, &h) != ESP_OK) return false;
  bool ok = (nvs_set_str(h, "nf_ssid", ssid ? ssid : "") == ESP_OK) &&
            (nvs_set_str(h, "nf_psk",  psk  ? psk  : "") == ESP_OK) &&
            (nvs_commit(h) == ESP_OK);
  nvs_close(h);
  return ok;
}

#endif  // MDB_NET_OTA_HEADLESS || MDB_NET_OTA_STA

#ifdef MDB_NET_OTA_HEADLESS

// Stash net-flash request in nvs_sel and reboot. After the reboot the
// selector reads nf_pending, brings WiFi up, and listens for `timeout_s`
// seconds before falling through to the normal menu.
//
// The CLIENT picks the target slot in its wire-format header — this
// helper just opens the listening window (hybrid design: caller-bound
// only on the menu-mode path; headless lets the operator flash either
// slot in one session).
//
// Returns false if NVS could not be written (caller stays running so
// it can surface the error). On success this function does not return.
static inline bool request_net_flash(const char* ssid, const char* psk,
                                     uint16_t timeout_s) {
  if (!netota_internal::ensure_nvs_sel_inited()) return false;
  nvs_handle_t h;
  if (nvs_open_from_partition("nvs_sel", "mdb", NVS_READWRITE, &h) != ESP_OK) return false;
  bool ok = (nvs_set_str(h, "nf_ssid", ssid ? ssid : "") == ESP_OK) &&
            (nvs_set_str(h, "nf_psk",  psk  ? psk  : "") == ESP_OK) &&
            (nvs_set_u16(h, "nf_timeout_s", timeout_s) == ESP_OK) &&
            (nvs_set_u8 (h, "nf_pending",   1) == ESP_OK) &&
            (nvs_commit(h) == ESP_OK);
  nvs_close(h);
  if (!ok) return false;

  // Reboot into the selector. Don't go through return_to_selector()
  // because the caller may want to log first; we still need otadata to
  // point at factory so the selector runs.
  const esp_partition_t* p = esp_partition_find_first(
      ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, nullptr);
  if (!p) return false;
  esp_ota_set_boot_partition(p);
  delay(50);
  esp_restart();
  return true;  // unreachable
}

#endif  // MDB_NET_OTA_HEADLESS

}  // namespace mdb

#endif  // MDB_DUALBOOT
