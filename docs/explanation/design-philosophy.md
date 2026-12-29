# Optics / ui Design Philosophy

This document articulates the foundational architectural principles and design philosophy of the Optics graphics and UI stack (`app` ➔ `{window, ui ➔ text}` ➔ `gfx`, where `ui` and `window` remain strictly isolated).

---

## 1. Core Principles

### I. Minimal Orthogonality
Every system layer and primitive must solve **one independent physical problem**.
- Primitives must never overlap in responsibility.
- Primitives must never combine multiple orthogonal concepts into a compound helper at the core engine level.
- Higher-level interaction patterns (`<optics/ui/patterns.h>`: tabs, combobox, modal, tree view, popup menu, datagrid, command palette — ADR-0188, ADR-0192) compose cleanly on top of the core primitives without leaking pattern-specific state into the layout or render kernel.

### II. Single Opts Descriptor Paradigm
Every widget exports **exactly one** canonical C entry point that accepts a single typed options struct pointer (`const optics_ui_<widget>_opts *opts`) and returns a uniform `optics_ui_response`:
```c
optics_ui_response optics_ui_<widget>(optics_ui *ui, const optics_ui_<widget>_opts *opts);
```
- **Zero Dual-API Tiers**: Eliminate the duality of terse vs extended (`_ex`) APIs.
- **Zero Parameter-Derived Suffixes**: Eliminate functions derived purely from argument variations (e.g. `_wrapped`, `_primary`, `_subtle`, `_vertical`, `_active`, `_tinted`).
- **Modern C23 Baseline**: Full standard C23 adoption (`-std=c23`). Native `nullptr`, `{}` zero-initialization, fixed underlying enums (`enum name : uint32_t`), `[[nodiscard]]`, and compound literals (`&(optics_ui_<widget>_opts){...}`). No legacy pre-C23 shims.

### III. Composition Over Specialization
- Variants in visual hierarchy (e.g. primary vs subtle vs link) or presentation mode (e.g. checkbox box vs switch vs radio) are expressed as plain data enums inside the option struct, not as separate functions or widget kinds.
- Higher-level widgets are composed by nesting primitives (e.g., Table = `Scroll` + `Row` loop + `Selectable`/`Button`/`Label`).

### IV. Strict Four-Layer Separation
The GUI stack is separated into four strictly isolated layers:

```text
┌─────────────────────────────────────────────────────────────┐
│ Layer 1: Overlay System (Place & Z-Bands)                   │
│   Escapes normal layout flow and parent clipping.           │
├─────────────────────────────────────────────────────────────┤
│ Layer 2: Viewport & Camera System (Scroll)                  │
│   GPU scissor clipping, translation matrix, wheel routing.  │
├─────────────────────────────────────────────────────────────┤
│ Layer 3: Layout Flow System (Row / Column / Grid)           │
│   2D geometric constraint solvers (Flexbox & Grid).         │
├─────────────────────────────────────────────────────────────┤
│ Layer 4: Data Atoms (Label, Icon, Image, Button, etc.)      │
│   Irreducible data-bound state machines and pixels.         │
└─────────────────────────────────────────────────────────────┘
```

---

## 2. The Layered System Model

### Layer 1: Overlay System (`optics_ui_place_begin` / `optics_ui_place_end`)
- **Single Responsibility**: Manage elements that escape normal layout flow and parent scissor clipping.
- **Physics**: Maintains Z-band ordering (`BACKDROP`, `CHROME`, `POPUP`, `MODAL`, `TOOLTIP`, `NOTIFY`), automatic collision detection with display boundaries (auto-flip on edge collision), and transient lifecycle (Esc and click-outside dismissal).
- **Invariance**: `place` does not dictate how children are laid out or scrolled; it only manages spatial coordinates and overlay occlusion.

### Layer 2: Viewport & Camera (`optics_ui_scroll_begin`)
- **Single Responsibility**: Transform and clip rendered output when content extent exceeds available bounds.
- **Physics**: Applies GPU scissor clipping and `(-scroll_x, -scroll_y)` world matrix translation. Intercepts mouse wheel/touch drag and manages scrollbar thumb interaction.
- **Invariance**: `scroll` is not a layout system. It does not arrange children; it only provides a moving viewing window over a layout container.

### Layer 3: Layout Flow (`optics_ui_row_begin`, `optics_ui_column_begin`, `optics_ui_grid_begin`)
- **Single Responsibility**: Solve 2D box positioning $(x, y, w, h)$ for child nodes.
- **Physics**:
  - **1D Flexbox Flow (`optics_ui_row_begin`, `optics_ui_column_begin`)**: Main-axis slack distribution (`flex`), cross-axis alignment (`cross`), inter-child spacing (`gap`, `pad`), panel styling (`bg`, `border`, `radius`).
  - **2D Planar Grid (`optics_ui_grid_begin`)**: Column and row track partitioning (`columns`, `row_height`), multi-cell spans (`col_span`, `row_span`), explicit planar positioning (`grid_col`, `grid_row`), and dense Bento auto-packing (ADR-0104).
- **Invariance**: Layout containers do not perform GPU viewport clipping and do not escape parent coordinates. 1D Flex and 2D Grid are completely orthogonal and freely nestable to arbitrary depths.

### Layer 4: Data & Interaction Atoms
Canonical orthogonal widget primitives:
1. **`optics_ui_label`**: Typography atom (headings, body, wrapped and rich styled text with optional interactive link spans).
2. **`optics_ui_icon`**: Format-agnostic vector symbol rendering (`optics_ui_icon_desc`, ADR-0174).
3. **`optics_ui_image`**: Raster texture rendering with intrinsic/aspect-ratio sizing and `FILL`/`CONTAIN`/`COVER` fitting.
4. **`optics_ui_viewport`**: Retained GPU/display-list viewport surface (ADR-0181).
5. **`optics_ui_separator`**: 1D geometric dividing lines.
6. **`optics_ui_button`**: 0D transient pulse/action trigger (Default, Primary, Subtle, Link, Icon/Image content).
7. **`optics_ui_pressable_begin` and `optics_ui_pressable_end`** enclose the children of a custom interactive region.
8. **`optics_ui_checkbox`**: 0D discrete boolean toggle (Box, Switch, Radio appearance).
9. **`optics_ui_selectable`**: Row selection and highlight atom (for menus, lists, tabs, trees).
10. **`optics_ui_slider`**: 1D scalar value dragging along an axis.
11. **`optics_ui_split_handle`**: Interactive resize divider for split panes.
12. **`optics_ui_textedit`**: 1D/2D string buffer editing (single-line inputs and multi-line editors).

Higher-level interaction patterns (modals, comboboxes, tab strips, popup menus, tree views, datagrids, toast stacks, command palettes) are layered above these atoms in `<optics/ui/patterns.h>` (ADR-0188, ADR-0192).

---

## 3. The Uncompromising Quality Invariant

- **No Backward Compatibility Burden**: When an API or component is superseded by an orthogonal design, the old form is completely excised. No shims, deprecated aliases, or compatibility redirects are retained in the core library.
- **ABI & Performance Predictability**: Every widget state machine is retained and reconciled via stable 64-bit ID hashing; every frame produces deterministic draw command streams.
