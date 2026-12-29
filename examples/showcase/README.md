# Showcase Examples

Flagship desktop applications built on Optics. Unlike the minimal starters under
`examples/getting_started/`, a showcase combines all five core libraries
(`gfx`, `text`, `ui`, `window`, and `app`) into a complete desktop application
([ADR-0171](../../docs/adr/0171-curated-examples-taxonomy-and-showcase-design-system.md)).
For the Android NativeActivity host example, see
[`examples/android/`](../android/) and the
[Android guide](../../docs/how-to/run-on-android.md).

```sh
meson setup build -Dexamples=true
meson compile -C build
./build/examples/showcase/widget_gallery
./build/examples/showcase/default_theme
```

| Demo | Kind | Description |
|------|------|-------------|
| `widget_gallery` | interactive | Multi-page desktop UI shell: typography, controls, layout & data, overlays & DnD, and motion |
| `default_theme` | interactive | Zero-override visual audit of Optics' stock default themes (`Dark`, `Light`) |

For walkthroughs, hotkeys, and build options, see
[Run and Explore the Examples](../../docs/how-to/run-and-explore-examples.md).
