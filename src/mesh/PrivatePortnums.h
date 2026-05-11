// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 The Official Mesh Admin

#pragma once

/**
 * Port number assignments for this fork's private modules.
 * The Meshtastic spec reserves 256–511 for private/unregistered apps.
 * We claim 350–368 to stay well clear of upstream assignments at the
 * low end of that range (256 = PRIVATE_APP, 257 = ATAK_FORWARDER).
 * Note: 357 is deliberately skipped — it is claimed downstream by meshbot
 * for its remote hook management proxy (see meshbot `_PORTNUM_HOOKS_MGMT`).
 */

/// Capability discovery (CapabilitiesModule). Returns a bitmap of which
/// build-conditional private modules are compiled in on this image, so a
/// client can gray out UI for features the device doesn't carry (e.g.
/// WireGuard is ESP32-S3 only).  Modules that this fork's firmware always
/// ships are not represented in the bitmap — their presence is implicit
/// in connecting to a build of this fork.
#define PORTNUM_CAPABILITIES    350

/// Privacy mode control (PrivacyModeModule)
#define PORTNUM_PRIVACY_MODE    351

/// Raw LoRa frame injection (RawSendModule)
#define PORTNUM_RAW_SEND        352

/// Hop-count obfuscation control (HopObfuscationModule)
#define PORTNUM_HOP_OBFUSCATION 353

/// Rebroadcast timing jitter control (RebroadcastJitterModule)
#define PORTNUM_REBROADCAST_JITTER 354

/// Cover traffic injection (CoverTrafficModule)
#define PORTNUM_COVER_TRAFFIC 355

/// Multi-WiFi fallback configuration (MultiWifiModule) — ESP32 only
#define PORTNUM_MULTI_WIFI 356

/// Raw frame observation stream + control (RawRecvModule / RawRecvControlModule)
#define PORTNUM_RAW_RECV 358

/// WireGuard client control (WireGuardControlModule) — ESP32-S3 only
#define PORTNUM_WIREGUARD_CONTROL 359

/// Blackout / radio-silent TX gate (BlackoutModule)
#define PORTNUM_BLACKOUT 360

/// Hardware inventory identifier surface (HardwareInventoryModule)
#define PORTNUM_HARDWARE_INVENTORY 361

/// Bidirectional FSK side-channel (FskSideChannelModule)
#define PORTNUM_FSK_SIDE_CHANNEL 362

/// Radio chip device-error bitmap (RadioDiagnosticsModule)
#define PORTNUM_RADIO_DIAGNOSTICS 363

/// Aggressive non-cooperative TX path (PriorityTxModule)
#define PORTNUM_PRIORITY_TX 364

/// RF-fingerprinting countermeasures TX gate (RfFingerprintCountermeasuresModule)
#define PORTNUM_RFFI_COUNTERMEASURES 365

/// Originator-side pre-TX timing jitter (OriginatorTxJitterModule)
#define PORTNUM_ORIGINATOR_JITTER 366

/// Operator-deliberate "burn identity, go silent" primitive (PanicButtonModule)
#define PORTNUM_PANIC_BUTTON 367

/// Dualboot net-OTA control (DualbootControlModule) — ESP32 dualboot only.
/// Operator command to stash WiFi creds + reboot into selector net-flash mode.
#define PORTNUM_DUALBOOT_CONTROL 368

/**
 * Wire-format protocol version for this fork's private modules.
 *
 * Carried in the CapabilitiesModule (port 350) QUERY reply byte[1].  Bumped
 * when a reply layout changes on the wire (fields appended, semantics
 * changed). Adding a new command opcode does not require a bump.  Clients
 * MUST treat an unknown version as "newer than supported" and degrade.
 *
 * No per-module status reply carries a separate version slot — feature
 * negotiation happens via the capability bitmap below.  The WireGuard
 * config blob carries its own internal version (`WG_CONFIG_VERSION`) for
 * config-struct evolution; that is unrelated.
 */
#define PRIVATE_PROTO_VERSION 1

/**
 * Capability bitmap for the CapabilitiesModule (port 350) QUERY reply.
 *
 * Layout: bytes[2..3] = cap u16 LE.  Reply total = 4 bytes (cmd, version,
 * cap byte-low, cap byte-high).
 *
 * The bitmap reports **only build-conditional** features.  Modules that
 * this fork ships unconditionally (Privacy, RawSend, HopObfuscation,
 * RebroadcastJitter, CoverTraffic, RawRecv, Blackout, HardwareInventory,
 * FskSideChannel, RadioDiagnostics — including the windowed jamming/CU
 * detector — PriorityTx, the RFFI countermeasure TX gate, OriginatorTxJitter,
 * and the PanicButton primitive) have no bit — their presence is implicit
 * in connecting to a build of this fork.
 *
 * Bit positions are packed at the low end so future conditional features
 * have headroom.  Free positions: bits 6–15.
 */
#define CAP_BIT_MULTI_WIFI         (1u << 0)  ///< port 356 — ESP32 only
#define CAP_BIT_WIREGUARD_CONTROL  (1u << 1)  ///< port 359 — ESP32-S3 + HAS_WIREGUARD
#define CAP_BIT_RADIO_EUI          (1u << 2)  ///< sub-feature of HardwareInventory — set when radio chip exposes a factory EUI (LR1110 family)
#define CAP_BIT_REPLAY_COUNTER     (1u << 3)  ///< sub-feature of PrivacyMode (HAS_REPLAY_COUNTER)
#define CAP_BIT_RAW_RECV_SCAN      (1u << 4)  ///< sub-feature of RawRecv — multi-SF scan (HAS_RAW_RECV_SCAN)
#define CAP_BIT_DUALBOOT_NET_OTA   (1u << 5)  ///< port 368 — dualboot net-OTA trigger (MDB_DUALBOOT + MDB_NET_OTA_HEADLESS)
