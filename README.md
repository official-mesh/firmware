# Official Mesh Firmware

A privacy-focused fork of the [Meshtastic](https://meshtastic.org) firmware
for LoRa mesh radios. Adds anti-localization, anti-fingerprinting, and
traffic-analysis-resistance features to ESP32 and nRF52 nodes with SX1262 and
LR1110 radios.

**Project home:** [officialmesh.org](https://officialmesh.org) · [github.com/official-mesh](https://github.com/official-mesh)  
**Maintainer:** The Official Mesh Admin

> **The Official Mesh Firmware is not affiliated with, endorsed by,
> licensed from, or authorized by Meshtastic LLC or its maintainers.**
> "Meshtastic" is referenced here nominatively, to identify the upstream
> open-source project this firmware is a fork of.

The name is editorial. A project is whatever it calls itself, on its own
authority; upstream's leadership doesn't get a vote on which forks are
legitimate. This one calls itself the Official Mesh Firmware. The
absurdity of the claim is the point.

For the long version — what this is, why it exists, the threat model, and
the relationship to upstream — see [`ABOUT.md`](ABOUT.md).

## Quick start

```bash
pio run -e <env>                                  # build
pio run -e <env> -t upload --upload-port <port>   # flash
```

Common variants: `tbeam-s3-core`, `rak4631`, `heltec-v3`. The full set is in
`variants/`.

For dualboot ESP32-S3 setups (the Firmware alongside MeshCore on the same
hardware), use [Mesh Dualboot](https://github.com/official-mesh/dualboot).

## What's in the suite

The Firmware (this repo) is one component of a broader privacy-mesh suite.
The other components live in their own repositories:

| Repo | Purpose |
|------|---------|
| [`official-mesh/firmware`](https://github.com/official-mesh/firmware) (here) | Meshtastic firmware fork — adds privacy modules |
| [`official-mesh/android`](https://github.com/official-mesh/android)          | Android client for the firmware fork |
| [`official-mesh/python`](https://github.com/official-mesh/python)            | Python CLI for the firmware fork |
| [`official-mesh/meshbot`](https://github.com/official-mesh/meshbot)          | LLM-powered mesh radio bot; hosts the org's CLA and Code of Conduct |
| [`official-mesh/remote`](https://github.com/official-mesh/remote)            | Android remote-control surface for meshbot |
| [`official-mesh/dualboot`](https://github.com/official-mesh/dualboot)        | Boot selector for ESP32-S3 devices (this firmware ↔ MeshCore) |

## Privacy module reference

See [`PRIVATE_PORTS.md`](PRIVATE_PORTS.md) for the wire-protocol
specification of the Firmware's private-port modules (350–365). Modules include
`PrivacyMode`, `HopObfuscation`, `RebroadcastJitter`, `CoverTraffic`,
`RfFingerprintCountermeasures`, `MultiWifi`, `WireGuardControl`, and
others.

## License

Dual-licensed. See [`NOTICE.md`](NOTICE.md) for the full breakdown:

- Files derived from upstream Meshtastic firmware: **GPL-3.0**
- Files newly authored for the Firmware: **AGPL-3.0-only** © The Official Mesh Admin
- Design documentation (`PRIVATE_PORTS.md`): **CC-BY-SA-4.0** © The Official Mesh Admin

The combined work is permitted under [GPL-3.0 § 13](https://www.gnu.org/licenses/gpl-3.0.html#section13)
(the AGPL compatibility clause).

## Regulatory compliance

LoRa mesh radio operation is subject to local spectrum and licensing rules that vary by country (frequency band, transmit power, duty cycle, encryption restrictions, identification requirements, and license class). It is **your responsibility** as the operator to verify that any deployment of this firmware, on your hardware in your jurisdiction, complies with all applicable regulations. The maintainer makes no warranty that defaults shipped here are legal in your locale.

## Contributing

See [`CONTRIBUTING.md`](CONTRIBUTING.md). The Firmware's contribution model
is narrower than upstream's — read first, then file an issue.

## Security

See [`SECURITY.md`](SECURITY.md). The Firmware is itself a privacy and
anti-surveillance tool, so vulnerability reports are evaluated against
that posture, not against generic mesh-radio expectations.

## Verifying releases

Signed git tags and release artifacts are signed by:

    The Official Mesh Admin <officialmeshadmin@proton.me>
    GPG fingerprint: 9A18 814D 74A6 3138 9F95  6EA0 5F8D 7A5E ED20 3343

The public key is in [`KEYS`](KEYS) at the repo root, or fetch it from a
keyserver:

```bash
gpg --keyserver hkps://keys.openpgp.org --recv-keys 9A18814D74A631389F956EA05F8D7A5EED203343
```

Always verify the fingerprint matches the value above before importing.

```bash
gpg --verify firmware-<ver>.bin.asc firmware-<ver>.bin   # release artifact
git verify-tag v<ver>                                    # signed git tag
```

This is the same identity that signs encrypted vulnerability reports per
[`SECURITY.md`](SECURITY.md).
