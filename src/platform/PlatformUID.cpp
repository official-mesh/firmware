// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 The Official Mesh Admin

#include "PlatformUID.h"
#include "configuration.h"
#include <string.h>

#if defined(ARCH_ESP32)
#include "esp_mac.h"
#elif defined(ARCH_RP2040)
#include "pico/unique_id.h"
#endif

size_t getHardwareInventoryID(uint8_t out[PLATFORM_UID_MAX_BYTES])
{
    memset(out, 0, PLATFORM_UID_MAX_BYTES);

#if defined(ARCH_ESP32)
    // 48-bit factory eFuse MAC. Immutable: PrivacyMode rewrites the runtime
    // MAC but never touches eFuse.
#if defined(CONFIG_IDF_TARGET_ESP32C6) && defined(CONFIG_SOC_IEEE802154_SUPPORTED)
    if (esp_base_mac_addr_get(out) == ESP_OK)
        return 6;
#else
    if (esp_efuse_mac_get_default(out) == ESP_OK)
        return 6;
#endif
    return 0;

#elif defined(ARCH_NRF52)
    // 64-bit FICR DEVICEID — Factory Information Configuration Register (OTP).
    // Big-endian byte order so hex display reads naturally.
    const uint32_t hi = NRF_FICR->DEVICEID[1];
    const uint32_t lo = NRF_FICR->DEVICEID[0];
    out[0] = (uint8_t)(hi >> 24);
    out[1] = (uint8_t)(hi >> 16);
    out[2] = (uint8_t)(hi >> 8);
    out[3] = (uint8_t)(hi);
    out[4] = (uint8_t)(lo >> 24);
    out[5] = (uint8_t)(lo >> 16);
    out[6] = (uint8_t)(lo >> 8);
    out[7] = (uint8_t)(lo);
    return 8;

#elif defined(ARCH_RP2040)
    // 64-bit unique board ID, factory-programmed in the QSPI flash chip.
    pico_unique_board_id_t src;
    pico_get_unique_board_id(&src);
    memcpy(out, src.id, 8);
    return 8;

#elif defined(ARCH_STM32WL)
    // 96-bit unique device ID at 0x1FFF7590, factory programmed.
    const uint32_t u0 = HAL_GetUIDw0();
    const uint32_t u1 = HAL_GetUIDw1();
    const uint32_t u2 = HAL_GetUIDw2();
    out[0]  = (uint8_t)(u0 >> 24); out[1]  = (uint8_t)(u0 >> 16);
    out[2]  = (uint8_t)(u0 >>  8); out[3]  = (uint8_t)(u0);
    out[4]  = (uint8_t)(u1 >> 24); out[5]  = (uint8_t)(u1 >> 16);
    out[6]  = (uint8_t)(u1 >>  8); out[7]  = (uint8_t)(u1);
    out[8]  = (uint8_t)(u2 >> 24); out[9]  = (uint8_t)(u2 >> 16);
    out[10] = (uint8_t)(u2 >>  8); out[11] = (uint8_t)(u2);
    return 12;

#else
    // ARCH_PORTDUINO / native — no immutable hardware ID surface.
    return 0;
#endif
}
