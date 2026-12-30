---
id: ADR-0224
title: "Exact-version interfaces and platform interoperability"
status: draft
date: 2026-12-28
scope: [gfx, ui, text, window, crates, tests, tools]
amends: [ADR-0032, ADR-0036, ADR-0067, ADR-0069, ADR-0105, ADR-0135, ADR-0136, ADR-0173, ADR-0195, ADR-0196]
superseded_by: null
negative_knowledge: false
---

# 0224. Exact-version interfaces and platform interoperability

- Status: Draft
- Date: 2026-12-28
- Decider: Pending
- Decision record: Pending maintainer review

## Context and problem statement

The [pre-1.0 ABI](../reference/api.md#descriptor-abi-policy) already requires
matching headers, binaries and bindings. A byte count inside a theme passed
by value cannot change the calling convention. Copying a descriptor prefix
can split a pointer. A zero count also let some callers bypass the check.

Two other compatibility mechanisms reconstruct intent from incidental
data. A boolean expands to a fixed list of color spaces. A set of Vulkan
extension names silently enables operations on externally owned buffers.
Meanwhile a compositor or a desktop service can change independently of
the application. Removing protocol negotiation would break those peers.

## Decision

1. Require complete UI inputs, creation descriptors and themes from the
   linked version. Apply the same rule to statistics, device limits and
   DevTools metrics. Remove prefix copies and size fields. A null theme
   pointer selects the default. Creation copies a supplied palette, including
   transparent colors. Preserve geometry defaults and bound input counts
   independently of struct layout. Amend the size rules in
   [ADR-0032 §1](0032-lens-theme-tokens.md#decision),
   [ADR-0036 §1](0036-lens-input-clipboard-ime.md#decision),
   [ADR-0067 §5](0067-wayland-text-input-depth.md#decision),
   [ADR-0105, compatibility consequence](0105-lens-flow-wrap-and-stack-layout-and-surface-tokens.md#consequences),
   [ADR-0195 §§1 and 3](0195-runtime-devtools-architecture-and-gating.md#architectural-decisions)
   and [ADR-0196 §1](0196-a-field-is-one-widget-and-themes-are-literal.md#decision).
2. Amend [ADR-0069, surface negotiation](0069-color-management.md#decision).
   Select output from one ordered list, defaulting to sRGB. Metadata
   remains independent. Request dma-buf and sync-file features explicitly
   through the [device selector](0219-vulkan-device-qualification.md#decision).
   Keep native extensions available for independent uses such as window
   frame completion.
3. Replace raw-allocation comment waivers in
   [ADR-0135 §6](0135-host-allocation-attribution-and-contract.md#architectural-decisions),
   [ADR-0136 §§2 and 4](0136-device-less-by-design.md#architectural-decisions)
   and [ADR-0173 §6](0173-retire-vault-and-compat-scaffolding-strokes-as-contours.md#decision).
   UI and text use one [allocation path](../../libs/context_alloc.h) for
   contexts with and without devices. Free storage before releasing a
   retained device. The three font adapters keep their matching allocators.
   Check direct libc calls in the [existing boundary check](../../tools/check_library_purity.py).
   Use the module name `text` in log callbacks.

## Alternatives and evidence

- **Keep size tags for old applications.** A working cross-version ABI
  would also need stable calling conventions and layouts. The
  [context tests](https://github.com/formastack/optics/blob/574a5c7b81741469616a08570c0f8fc5b3ff444b/libs/ui/tests/test_context.c) exercise copying,
  transparent palettes, defaults and input bounds with current types.
  A size reported after a full write cannot protect a short output buffer.
  Device limits and UI statistics therefore return complete values. DevTools
  accepts a [complete metrics value or no metrics](https://github.com/formastack/optics/blob/574a5c7b81741469616a08570c0f8fc5b3ff444b/libs/ui/tests/test_devtools.c).
  The app and the inspector ship with the same version as the UI engine.
- **Accept both forms of each graphics request.** A second control needs
  precedence rules. The [selector tests](../../libs/gfx/tests/vulkan/test_vulkan_selection.c)
  distinguish native requirements, explicit features and mixed requests.
  [Surface tests](../../libs/gfx/tests/canvas/test_offscreen.c) cover
  invalid duplicate lists and cleanup.
- **Keep allocation exemptions at call sites.** A comment cannot establish
  which allocator owns memory. The [allocator test](https://github.com/formastack/optics/blob/574a5c7b81741469616a08570c0f8fc5b3ff444b/tests/optics/test_hostile_allocator.c)
  injects failures during creation. It separates the lifetime of a context
  from the lifetime of device upload caches and checks both at teardown.
- **Require the newest platform peer.** Keep the
  [xdg-shell controls](0218-configured-window-frame-ownership.md#decision)
  on servers without capability events. Preserve
  [AT-SPI activation](0103-platform-agnostic-accessibility-bridge-and-lazy-activation.md#decision)
  through an explicit address or desktop status. The
  [private bus test](https://github.com/formastack/optics/blob/574a5c7b81741469616a08570c0f8fc5b3ff444b/libs/window/tests/test_a11y_atspi.c) exercises a
  broker exposing only `IsEnabled` and checks the client-visible protocol.
  It cannot establish screen reader usability.
- **Require a UI clipboard request before every paste.** An app-owned
  editor can receive text directly from its host. Preserve that route.
  [Clipboard tests](https://github.com/formastack/optics/blob/574a5c7b81741469616a08570c0f8fc5b3ff444b/libs/ui/tests/input/test_clipboard.c) check that
  pending requests and queued replies retain independent focus targets.

## Consequences

Consumers must follow the [migration notes](../../CHANGELOG.md#unreleased)
and rebuild the whole stack. Native clients that relied on implied dma-buf
features must opt in. Custom allocators now see context and arena storage
and can fail those requests. The proposal adds no compatibility switches.

## References

- [Decision process](../governance.md#decisions)
- [Context allocation](../dev/standards/architecture.md#context-allocation)
- [ADR index](index.md)
