---
id: ADR-0226
title: "Isolate Android hardware verification from public CI"
status: draft
date: 2026-12-28
scope: [ci, build-system, tests]
amends: []
superseded_by: null
negative_knowledge: false
---

# 0226. Isolate Android hardware verification from public CI

- Status: Draft
- Date: 2026-12-28
- Decider: Pending
- Decision record: Pending maintainer review

## Context and problem statement

The Android proposal in [ADR-0225](0225-android-native-vulkan.md#decision)
requires driver and lifecycle evidence on a trusted runner. A job with USB
access can install packages and send input. The source repository accepts
public contributions. A device lab must also distinguish a working build
from a tested revision and from a revision that meets product budgets.

## Decision

Keep cross-compilation, package inspection, workflow lint and offline tests
on hosted runners for every change. Run the
[device workflow](https://github.com/formastack/optics/blob/574a5c7b81741469616a08570c0f8fc5b3ff444b/tools/android/ci-android-device.yml) in a separate
private repository with restricted write access. Its dedicated runner checks
out the protected Optics main branch. The lab owner controls the inventory,
disposable key, validation layer and performance limits outside the checkout.
The controller accepts a mode only. It cannot select a fork, ref or ADB target.

Build the APKs and shared SDK once per run. Exercise every configured phone
serially. Use observed drivers, API levels and kernel page sizes to establish
coverage. Check the device test plan against its results and compare artifact
identities across all devices. Separate calibration from qualification. Keep
raw samples in the private report so thresholds can be checked again.

Allow maintainers to require a successful nightly before the publication
step in [ADR-0222](0222-source-release-verification.md#decision). Bind
the report to both the private workflow attempt and the public release
commit. Check the latest nightly, including failures and pending runs.
Isolate read access to the controller from the job with publication rights.
Keep this requirement disabled during experimental support until the lab
is operational and budgets have been reviewed.

## Alternatives and evidence

- A branch condition on a public self-hosted workflow leaves the machine
  available to other workflows in the same repository. Follow
  [GitHub's runner guidance](https://docs.github.com/en/actions/reference/security/secure-use#hardening-for-self-hosted-runners).
- One build per phone allows parallel execution but makes the device
  comparison sensitive to signing, compiler and package differences.
  A shared build and serialized ADB sessions cost more elapsed time.
- Emulation can exercise framework behavior. It cannot supply the required
  physical GPU and driver observations. A single timing sample can miss
  regressions late in a session. Use repeated presentation samples and PSS
  measurements against a reviewed budget for each device.
- [Workflow tests](../../tests/project/test_android_ci.py),
  [matrix tests](https://github.com/formastack/optics/blob/574a5c7b81741469616a08570c0f8fc5b3ff444b/tools/android/test_matrix.py) and
  [release tests](https://github.com/formastack/optics/blob/574a5c7b81741469616a08570c0f8fc5b3ff444b/tools/android/test_release_gate.py) cover isolation,
  incomplete coverage and rejection of stale or inconsistent reports.

## Consequences

The [lab operator](https://github.com/formastack/optics/blob/574a5c7b81741469616a08570c0f8fc5b3ff444b/docs/dev/guides/android-qualification.md#provision-a-dedicated-runner)
must keep the controller template and the protected source branch in sync.
Evidence depends on the integrity of the controller, its runner and its
configuration. Artifact hashes identify the downloaded bytes. They cannot
attest to uncompromised hardware. A missing lab supplies no evidence.
An enabled release check blocks publication during outages. Hardware
qualification alone leaves the [platform support decision](0202-platform-support-tiers-and-thin-backends.md)
and the [remaining product checks](../dev/guides/release.md#android-device-qualification)
with maintainers.
