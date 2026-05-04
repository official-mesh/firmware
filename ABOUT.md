<!--
SPDX-License-Identifier: CC-BY-SA-4.0
SPDX-FileCopyrightText: 2026 The Official Mesh Admin
-->

# About the Official Mesh Firmware

## What this is

The Official Mesh Firmware is a privacy-focused fork of the open-source
Meshtastic firmware. It adds a suite of modules — collectively, the
*privacy modules* — that make individual nodes on a LoRa mesh harder to
identify, locate, or correlate against passive RF observation. The full
module list is in
[`PRIVATE_PORTS.md`](PRIVATE_PORTS.md); broadly, the categories are:

- **Identity** — node-identifier rotation, hardware-fingerprint suppression,
  attribution-resistant relaying.
- **Geometry** — hop-count obfuscation, rebroadcast jitter, anti-trilateration
  shaping.
- **Traffic** — cover traffic, priority-class shaping, send/receive raw
  modules for application-level countermeasures.
- **Radio** — RF-fingerprinting countermeasures, multi-SF scan, jamming
  detection.
- **Network** — multi-WiFi credential rotation, WireGuard control, an
  optional FSK side channel for out-of-band coordination.

The Firmware runs on the same hardware as upstream Meshtastic — ESP32 and
nRF52 LoRa boards with SX1262 or LR1110 radios — and remains
protocol-compatible with stock Meshtastic on the public ports. The privacy
features live on a private port range (350–365) that upstream nodes ignore.

## Why "Official"

The name is editorial. Upstream's leadership has been explicit that
third-party forks are not, in their view, real Meshtastic firmware. That
position has no force in either copyright or trademark law: open-source
licenses permit forks, and trademark only restricts *confusing*
representation — not the existence of the work itself.

A project is whatever it calls itself, on its own authority. This one
calls itself the **Official Mesh Firmware**, and "the Firmware" in
running prose where the full name would be tiresome. The absurdity of
the claim is the point. There is no authority that grants such labels in
open source; forks cannot be made illegitimate by displeasure. The name
records the displeasure and proceeds anyway.

## Relationship to Meshtastic

The Firmware is a fork of the **open-source Meshtastic firmware**. The
code lineage is real and acknowledged: the upstream copyright notices are
preserved per the GPL, modifications are documented in version control,
and the build system, hardware support, protocol surface, and core
functionality all derive from upstream's work. Where the Firmware
modifies upstream files, those modifications stay under upstream's
GPL-3.0 license.

The Firmware is **not** a Meshtastic project. There is no affiliation, no
endorsement, no licensing relationship, and no shared governance with
**Meshtastic LLC** or the Meshtastic project's leadership. It was
released without their cooperation. They have made it clear they do not
welcome it.

This matters because the project the Firmware is a fork *of* (the
open-source firmware) and the organization that controls the trademark
*for* (a private LLC) are not the same thing. Open-source software, by
design, permits forks. Trademark law does not give the rights holder
the power to prevent forks from existing — only the power to prevent
third parties from confusingly representing their forks as endorsed
products of the rights holder.

The Firmware uses the Meshtastic name nominatively, in keeping with the
standard [nominative-fair-use doctrine](https://en.wikipedia.org/wiki/Nominative_use)
recognized in U.S. trademark law: to identify the upstream codebase this
work is derived from. The "Official" in the project's own name is a
self-declaration about the *Firmware*, not about Meshtastic; it claims
no endorsement or affiliation with Meshtastic LLC, and the disclaimer
elsewhere in this document is sincere.

## Threat model

The Firmware is designed to defeat **passive RF observation** of a LoRa
mesh by an adversary who:

- Can receive the LoRa spectrum in the area of interest.
- Has access to the network's PSK or operates outside the cryptographic
  layer entirely (e.g., observing physical-layer features rather than
  decrypting payloads).
- Wants to identify, locate, count, or correlate participants in the
  mesh — not necessarily to read their messages.

Specific attacks the Firmware aims to defeat or degrade:

- **Long-term node identification** — same hardware fingerprinting itself
  the same way over time.
- **RF localization** — trilateration, time-of-flight, hop-count analysis.
- **Traffic analysis** — inferring social graph, activity patterns, or
  message routing from packet timing and direction.
- **Hardware fingerprinting** — distinguishing one SX1262 module from
  another by per-device manufacturing variance.
- **Network-presence inference** — distinguishing "an active node here"
  from "background noise."

The Firmware is **not** designed to defeat:

- Active adversaries who can transmit (jamming, spoofing, MITM at the
  radio level — partial countermeasures exist but this isn't the design
  center).
- Adversaries with a backdoor on the device or a side channel via
  companion software.
- Adversaries with operational visibility into the *people* using the
  mesh (informants, physical surveillance, OSINT correlation outside
  the radio layer).

Each module has its own threat-model notes in `PRIVATE_PORTS.md`.

## Why this exists

The core motivation is research. There are open questions in mesh-radio
privacy that the upstream firmware doesn't address — partly because the
upstream project's design priorities are elsewhere, partly because some
of the relevant work touches design choices upstream has explicitly
declined to revisit. The Firmware is a place to do that work without
asking permission.

The Firmware is open-source software released under AGPL-3.0-only (for
new files) and GPL-3.0 (for upstream-derived files). Anyone is free to
fork it, redistribute it, run it, modify it, or build their own
derivative — including, naturally, under a different name. The
official-sounding label is satirical, not territorial; the work is
the point of the work.

## What's deliberately not in scope

- **iOS client.** Maintained without test devices is maintained
  unreliably. The companion Android client
  ([`official-mesh/android`](https://github.com/official-mesh/android))
  drops iOS support; users wanting iOS can run upstream Meshtastic-iOS
  against the public Meshtastic-compatible ports of a node running the
  Firmware, with the expected loss of access to private-port features.
- **Asymmetric radio features.** The Firmware's features must work
  across both SX1262 and LR1110 transceiver families. Capabilities
  that exist on only one chip family (GNSS, WiFi-on-radio, etc.) are
  out of scope for the privacy-feature surface.
- **Other LoRa mesh ecosystems.** The Firmware is currently a
  Meshtastic-flavored firmware. Future versions may expand to other
  LoRa mesh ecosystems; for v1, scope is limited to Meshtastic-protocol
  hardware.

## Authorship

The Firmware is authored by **The Official Mesh Admin**, a pseudonym
matched in register, if not in scope of jurisdiction, to the project's
own name. The pseudonym exists for opsec reasons related to the
privacy-research subject matter; it is not an attempt to obscure the
work's origin or evade accountability for it. See
[`NOTICE.md`](NOTICE.md) for the authorship-claim mechanism.

## Further reading

- [`PRIVATE_PORTS.md`](PRIVATE_PORTS.md) — wire-protocol specification
  for the privacy modules.
- [`NOTICE.md`](NOTICE.md) — licensing and authorship.
- [`CONTRIBUTING.md`](CONTRIBUTING.md) — the Firmware's contribution model.
- [`SECURITY.md`](SECURITY.md) — vulnerability reporting and
  threat-model context.
