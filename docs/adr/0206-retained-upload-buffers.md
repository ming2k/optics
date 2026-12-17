---
id: ADR-0206
title: "Retain coherent upload buffers across image updates"
status: accepted
date: 2026-12-16
scope: [gfx, bindings, tests]
superseded_by: null
negative_knowledge: true
---

# ADR-0206: Retain coherent upload buffers across image updates

- Status: Accepted
- Date: 2026-12-16

## Context and Problem Statement

A producer keeping a complete CPU snapshot can already supply the exact
source layout for an image transfer. Packing that source into another
allocation on every update duplicates memory traffic.

## Decision Drivers

Preserve the existing frame plan, batching, image copy-on-write and fence
retirement rules. Keep the caller independent of Vulkan synchronization
and allow it to choose a fallback when a write would block.

## Architectural Decisions

Expose an opaque, single-owner upload buffer through C and Rust. Acquire
zeroed coherent memory from the device pool with an exact payload size.
The host handle retains the device. The caller serializes host access.
A mutable view expires before submission. A subsequent write requires a
successful nonblocking ownership check after polling pending uploads.

A same-device upload holds a staging reference through completion. The
submission uses the existing upload node with the image pitch and the
region's byte offset. Only one pending list can own the intrusive link.
A concurrent second read packs into separate staging. Dropping the host
handle releases the device reference independently of the submission.
Only the last staging reference returns the allocation to the idle pool.

## Consequences

Callers choose a live storage budget and handle acquisition failure.
Coherent memory can have high CPU read costs. Prefer direct writes and
reuse the existing strided update path for ordinary CPU snapshots.
Integration coverage exercises a nonzero region origin, busy writes,
duplicate reads and host release before completion.

## Rejected Alternatives & Negative Knowledge

Allowing writes while a batch is still open can corrupt an earlier upload.
Waiting for that batch on the recording thread can prevent submission.
Retaining the device from its own pending list would create a cycle.
