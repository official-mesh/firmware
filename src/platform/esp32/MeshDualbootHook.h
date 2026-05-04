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

}  // namespace mdb

#endif  // MDB_DUALBOOT
