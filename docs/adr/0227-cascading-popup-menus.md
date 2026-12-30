---
id: ADR-0227
title: "Cascading popup menus in one transient"
status: draft
date: 2026-12-28
scope: [ui]
amends: []
superseded_by: null
negative_knowledge: false
---

# 0227. Cascading popup menus in one transient

- Status: Draft
- Date: 2026-12-28
- Decider: Pending
- Decision record: Pending

## Context and problem statement

The menu pattern in [ADR-0188](0188-interaction-patterns-and-navigation-stack.md)
renders a flat list. A child menu needs to escape its parent's bounds and
remain inside its dismissal region. The user may cross an adjacent row on
the way to a distant child item.

## Decision

Use one transient slot for the root. Each expanded branch builds an
interactive nested place in the popup band of the
[single placement tree](0060-lens-single-tree-placement-and-z-bands.md).
A press in an interactive placed descendant counts as inside its ancestors.
Arrange the child against the solved trigger row and parent edge in the
same frame. Prefer the right side, then the side with more room, and clamp.

Each level retains its focused item, open branch and pointer state.
Hover schedules frames until the dwell expires. A bounded triangle from the
trigger to the child's near edge delays switching during diagonal travel.
Clicks bypass dwell. The deepest level handles keys and consumes a back
action before the parent can see it. A leaf may opt into repeated activation.

C and Rust use a single array. A leading range describes the root. Branches
reference ranges after their containing level, which excludes cycles.
Bounds checks and a limit of 16 levels bound traversal. The result is a leaf
index in that same array. Application data stays with the caller.

## Alternatives and evidence

Independent transient slots would require a separate mechanism to remove
orphans and synchronize Escape. Nested pointer arrays would complicate
binding storage and lifetimes. Application timers would duplicate input and
redraw scheduling. The existing placement tree already records ownership.

## Consequences

Flat menus keep their zero-initialized defaults. Rebuild bindings and native
consumers together because both menu descriptors change size. Keep item
ordering stable during a session. Test hover, click, diagonal travel, edge
flipping, long lists, repeated actions and dismissal in
[the menu tests](https://github.com/formastack/optics/blob/574a5c7b81741469616a08570c0f8fc5b3ff444b/libs/ui/tests/patterns/test_menu.c).
