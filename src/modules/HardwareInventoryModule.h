// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 The Official Mesh Admin

#pragma once

#include "PrivatePortnums.h"
#include "SinglePortModule.h"

/**
 * Command byte: read the canonical inventory ID — the MCU's factory-burned
 * OTP unique identifier. Always available (width depends on platform).
 *
 * Reply (variable, sent to phone):
 *   byte[0]              = 0x01  (echoes command opcode)
 *   byte[1]              = width_bytes  (6 / 8 / 12 / 0 if no surface)
 *   bytes[2 .. 1+width]  = uid bytes (big-endian, MSB-first)
 */
#define INVENTORY_CMD_GET_ID 0x01

/**
 * Command byte: read the radio chipEUI — the LR1110's factory-burned 64-bit
 * EUI from OTP. Supplementary; SX126x has no equivalent.
 *
 * Reply (2 or 10 bytes, sent to phone):
 *   byte[0]            = 0x02  (echoes command opcode)
 *   byte[1]            = width_bytes  (8 on LR1110, else 0)
 *   bytes[2..9]        = eui bytes (only present when width_bytes == 8)
 *
 * Clients should consult CapabilitiesModule (port 350) bit
 * CAP_BIT_RADIO_EUI before issuing this; on builds without an LR1110 the
 * reply has width_bytes == 0 and no body.
 */
#define INVENTORY_CMD_GET_RADIO_EUI 0x02

/**
 * HardwareInventoryModule — surfaces the device's immutable factory
 * identifiers for owner-side asset inventory. Local-only: replies are sent
 * via `sendToPhone`, never broadcast on the mesh, and the module rejects
 * any packet not addressed to this node.
 *
 * The MCU OTP UID (eFuse on ESP32, FICR DEVICEID on nRF52, unique-board-id
 * on RP2040, HAL UID on STM32WL) is the canonical inventory key. PrivacyMode
 * rotates the runtime MAC; this value is read directly from silicon and is
 * unaffected by identity rotation.
 *
 * On LR1110-equipped boards a second command surfaces the radio chipEUI as a
 * supplementary accessor — useful as additional info to record, but never
 * the primary inventory key.
 *
 * No cryptographic attestation: the goal is stable identity for the owner's
 * records, not unforgeable proof. Replies contain raw factory bytes.
 *
 * Controlled via packets on portnum PORTNUM_HARDWARE_INVENTORY (361).
 */
class HardwareInventoryModule : public SinglePortModule
{
  public:
    HardwareInventoryModule();

    virtual ProcessMessage handleReceived(const meshtastic_MeshPacket &mp) override;

  private:
    void sendInventoryID(const meshtastic_MeshPacket &mp);
    void sendRadioEUI(const meshtastic_MeshPacket &mp);
};

extern HardwareInventoryModule *hardwareInventoryModule;
