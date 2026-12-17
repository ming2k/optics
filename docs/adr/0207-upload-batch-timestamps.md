---
id: ADR-0207
title: "Measure graphics upload batches separately from frame commands"
status: accepted
date: 2026-12-16
scope: [gfx, tests]
superseded_by: null
negative_knowledge: true
---

# ADR-0207. Measure graphics upload batches separately from frame commands

- Status: Accepted
- Date: 2026-12-16

## Context and Problem Statement

The device submits batched texture and buffer transfers on their own command
buffer. Frame timestamps cannot bracket those commands. The time from CPU
submission return to a rendering fence also includes other work and can
overlap the transfer.

## Decision Drivers

Keep profiling optional. Preserve queue order, avoid waits, and retain query
storage if an upload outlives its initiating frame or surface.

## Architectural Decisions

An opted-in frame slot owns a reusable timestamp pool. The first command in
each nonempty batch associates it with the current frame on that thread
and device. The outer flush closes the pair. Nested scopes share a pair.
The submission retains the pool through fence retirement. Slot reuse reads
only complete samples after polling pending uploads. Counter subtraction
uses the graphics queue's valid timestamp bits.

Collect the sum of batch spans under the caller's label alongside existing
frame results. Report zero when no batch started. Omit incomplete samples,
unsupported timestamps and samples exceeding the bounded query capacity.

The frame scope budget and upload result have independent storage. A full
scope array must still leave room for a completed upload aggregate. A begin
beyond the depth or scope budget consumes its matching end without popping
the parent. The slot discards unmatched state at reuse.

The C collection count reports total availability, including when the
caller supplied a shorter buffer. The Rust binding owns a bounded stack
buffer sized from the public header and visits completed labels. Hosts own
submission identity and output attribution. They cannot infer presentation
from these samples.

## Consequences

These spans include dependencies inside each batch. They exclude pre-frame
work and individual transfers outside batches. Concurrent producers sharing
a device batch share its measurement. Diagnostic runs can perturb scheduling,
so validate presentation separately with profiling off.

The [recording guide](../how-to/record-and-present-a-frame.md#measure-a-submission)
covers slot reuse. The `upload_batch` integration test exercises suspension
of excess scopes, short reads, a saturated result array, empty batches and
retirement after the surface is destroyed.

## Rejected Alternatives & Negative Knowledge

A frame command buffer cannot time independent submissions by placing
markers around their host calls. A query pool owned solely by a frame slot
could be reset or destroyed while an upload still references it. Waiting
on every upload would serialize the workload being measured.
