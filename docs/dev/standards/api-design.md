# API design

## Parameters

Distinguish operands from configuration. For public C functions, use at
most four parameters and at most one typed descriptor. Group additional
configuration in a single `const optics_<mod>_<item>_opts *` or `_desc *`.

- Creation and widget calls take a descriptor even for small configurations.
- Keep scalar accessors and lifecycle operations positional.
- Pure math and geometry kernels, including path verbs, keep operands
  positional and are exempt from the parameter limit under
  [ADR-0166](../../adr/0166-one-way-library-graph-and-enforced-invariants.md).

Express variants through fields such as `variant` or `axis`. Avoid suffixes
such as `_ex`, `_wrapped`, `_sized` and `_primary`. Pass item configuration
directly rather than mutating the next item implicitly. Allow caller-side
iteration when callbacks add no functionality.

## Initialization and results

Document required fields and defaults. Use the published initializer for
tagged descriptors, including `OPTICS_GFX_CANVAS_DESC_INIT`. Use a compound
literal when omitted fields accept zero initialization.

```c
optics_ui_response response = optics_ui_button(ui, &(optics_ui_button_opts){
    .label = "Save",
    .variant = OPTICS_UI_BUTTON_PRIMARY,
});
```

Fallible operations return `optics_gfx_result` or a typed response. Specify
when output parameters become valid and what remains owned on failure.
Queries may return values directly. Avoid bare integer error codes.

## Ownership and lifetime

Document the contract of each pointer, buffer and handle at its declaration.
Specify the lifetime of referenced data separately from the descriptor.

| Contract | Guarantee |
| :--- | :--- |
| Copied | The caller can reuse the source once the copy completes. |
| Borrowed | The owner keeps the object valid through a named event or operation. |
| Retained | The recipient holds its own reference and releases it when finished. |
| Transferred | State when responsibility passes to the recipient and how it releases the resource. |

For example, [timestamp labels](../../../libs/gfx/include/optics/gfx/core.h)
must survive collection on slot reuse. Stack storage is safe only if it
outlives the entire borrow. Manage persistent state through explicit
objects, stores or handles. Follow the [UI allocation contract](architecture.md#steady-state-ui-allocation)
within the frame loop.

## Review

Check new declarations against these rules and the binding surface.
Regenerate the [symbol reference](../../reference/symbols.md) with
`python3 tools/gen_symbols.py` after changing exported symbols.
