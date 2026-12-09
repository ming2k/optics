# Showcase Examples

Flagship desktop applications built on Optics. Unlike the minimal starters under
`examples/getting_started/`, a showcase combines all layers of the core stack
(`gfx` rendering + `text` + `ui` + `window` + `app`) into a complete
program with native Wayland cursor-shape and fractional HiDPI support
([ADR-0171](../../docs/adr/0171-curated-examples-taxonomy-and-showcase-design-system.md)).

The taxonomy is two directories — starters and showcases — and it is current. The
inventory is not frozen: ADR-0174 retired `material_gallery` and `scene_studio`
along with the libraries they demonstrated, so one showcase remains.

```sh
meson setup build -Dexamples=true
meson compile -C build
./build/examples/showcase/widget_gallery
```

| Demo | Kind | Description |
|------|------|-------------|
| [`widget_gallery`](#widget_gallery) | interactive | Multi-page desktop UI shell: typography, controls, data views, overlays, drag-and-drop, and motion |
| [`default_theme`](#default_theme) | interactive | Zero-override visual audit of Optics' stock default themes (`Dark`, `Light`, `Classic Dark`, `Classic Light`) |

---

## widget_gallery

The flagship `optics_ui` composition showcase. A resizable sidebar, dark/light
theme polarity, 90%/100%/115% text scales, and a reduced-motion toggle frame five
pages:

1. **Typography** — optical type scale, Sans/Serif/Mono switching, and CJK +
   Latin + BiDi shaping.
2. **Controls** — button variants, checkboxes, segmented controls, sliders, and
   IME-aware text editing.
3. **Layout & Data** — closable tab strip, responsive 3-column grid cards, tree
   view, and a sortable/resizable data grid.
4. **Overlays & DnD** — anchored popup menu, centered modal dialog, and native
   drag-and-drop source and drop zone.
5. **Motion** — interactive closed-form spring physics playground
   (`<optics/ui/motion.h>`).

### Interactive Hotkeys

- `1`–`5`: Switch to the corresponding page
- `Esc`: Exit

---

## default_theme

Zero-override visual audit of Optics' stock themes and widget skins, structured
as a classic desktop **Settings** application. Sets no custom colors, style
atoms, or skin overrides: every widget renders straight from
`optics_ui_theme_dark()`, `optics_ui_theme_default()`, and
`optics_ui_theme_classic()` across a resizable tonal sidebar, live keyword
filtering, and five distinct interactive sections (**General**, **Appearance**,
**Security**, **Notifications**, **About**).

```sh
./build/examples/showcase/default_theme
```
