# Contributing to the Official Mesh Firmware

The Firmware is a small project run by one author working under a
pseudonym. The contribution model below reflects that, not corporate-FOSS
conventions.

## Filing issues

Bug reports, feature requests, and threat-model challenges are welcome via
GitHub Issues. Useful reports include:

- The Firmware version (commit hash) you're running.
- Hardware (board variant, radio chip — `SX1262` or `LR1110`).
- A specific reproduction, with logs if possible.

For privacy-relevant findings — i.e., something the Firmware is supposed to defend
against but doesn't — see [`SECURITY.md`](SECURITY.md) instead.

## Submitting changes

1. Fork the repository.
2. Make your changes on a feature branch.
3. Open a pull request with a description of *what* and *why*.

By submitting a PR you're agreeing that your contribution is licensed
under the **existing license of each file you touch** — AGPL-3.0-only for
new files, GPL-3.0 for modifications to upstream-derived files. The full
list of AGPL-licensed novel files lives in
[`LICENSES/AGPL_FILES.txt`](LICENSES/AGPL_FILES.txt); everything else is
upstream-derived GPL-3.0.

For changes that touch any file listed in `LICENSES/AGPL_FILES.txt`, you
must additionally sign the suite's
[Contributor License Agreement](https://github.com/official-mesh/meshbot/blob/main/CLA.md),
hosted in the [`official-mesh/meshbot`](https://github.com/official-mesh/meshbot)
repo. Sign it the same way as for meshbot — by adding the agreement
statement as a comment on your first PR (see the **How to sign** section in
`CLA.md`). The CLA exists so that the Maintainer can offer the AGPL code
under alternative commercial terms; contributors retain copyright in their
contributions.

Modifications to upstream-derived GPL-3.0 files do **not** require the CLA.

## Scope and what gets merged

The Firmware is opinionated about what belongs in its privacy-module surface.
Things that are likely to land:

- New countermeasures against documented attacks on LoRa mesh privacy.
- Bug fixes, hardware support, build-system improvements.
- Better documentation and threat-model notes.
- Symmetric radio features (work on both SX1262 and LR1110).

Things that probably won't land:

- Convenience or user-experience features that don't relate to privacy.
- Asymmetric radio capabilities (GNSS, WiFi-on-radio, chip-specific
  features). See [`ABOUT.md`](ABOUT.md) for the rationale.
- Anything that introduces a "verified author" or attestation mechanism for
  Firmware devices themselves. (The Firmware is explicitly anti-attestation
  for device identity; shared secrets for non-identity purposes are fine.)

If you're unsure whether a change is in scope, file an issue first to
discuss.

## Code style

Run `trunk fmt` before submitting. The CI gate rejects unformatted code.

Coding conventions follow the upstream Meshtastic firmware's conventions
where possible — naming patterns, module framework, threading model — so
that diffs against upstream remain legible. New Firmware modules use the
`SinglePortModule` template pattern; see existing modules in `src/modules/`
for examples.

## License headers on new files

New files must carry SPDX headers. For C++ source/header files:

```
// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: <year> <your name or pseudonym>
```

For markdown documentation:

```
<!--
SPDX-License-Identifier: CC-BY-SA-4.0
SPDX-FileCopyrightText: <year> <your name or pseudonym>
-->
```

If your contribution modifies an existing upstream-derived file, do **not**
change its license header. Modifications to GPL-3.0 files inherit the
GPL-3.0 license; this is consistent with the dual-licensing arrangement
described in [`NOTICE.md`](NOTICE.md).

## Response time and project pace

The Firmware is maintained by one person. Responses to issues and PRs may take
days or weeks. The project does not have a release schedule; releases
happen in bulk, on the maintainer's timeline.

If your change is time-sensitive, fork — that's the whole point of an
open-source license.

## Code of conduct

See [`CODE_OF_CONDUCT.md`](CODE_OF_CONDUCT.md). It's brief.

## Not a community-managed project

The Firmware is intentionally not modeled on a community-managed FOSS project.
There is no Discord, no governance committee, no roadmap voting, no
working groups, no quarterly contributor sync. Communication happens on
GitHub. If a feature you want isn't being addressed and you're frustrated,
the AGPL gives you the right to fork and the freedom to do it. That right
is the point.
