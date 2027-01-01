---
id: ADR-0239
title: "Memory-only platform font discovery option for optics-text"
status: accepted
date: 2027-01-01
scope: [text]
amends: []
superseded_by: null
negative_knowledge: false
---

# 0239. Memory-only platform font discovery option for optics-text

- Status: Accepted
- Date: 2027-01-01
- Decider: Project maintainer
- Decision record: On 2027-01-01 the project maintainer added a
  discovery-free platform font backend (`txt_platform_font_memory.c`)
  selected via `-Dtext_font_discovery=none` or automatically on `wasi`.

## Context and problem statement

`optics-text` already isolates OS font discovery behind
`txt_platform_font.h` and supports runtime registration of in-memory
TTF/OTF/TTC families via `optics_text_register_font_family`
([ADR-0228](0228-custom-font-fallback-chains-and-unregistration.md)).
However, `libs/text/meson.build` unconditionally required Fontconfig,
DirectWrite, CoreText or Android NDK font APIs and aborted on any other
target or sandboxed build.

## Decision

Add a Meson option `text_font_discovery` (`auto`, `system`, `none`,
default `auto`) and a zero-dependency C23 backend
`libs/text/src/txt_platform_font_memory.c` implementing
`txt_platform_font.h` by returning empty system font lists. When
`text_font_discovery=none` or `(auto && host_machine.system() == 'wasi')`,
`libs/text/meson.build` compiles `txt_platform_font_memory.c` without
requiring OS font-discovery libraries. Applications supply fonts
explicitly through `optics_text_register_font_family`.

## Alternatives and evidence

- **Bundling a default font inside `liboptics_text`**: Violates
  [ADR-0174](0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md)
  and bloats the library with opinionated typography assets.
- **Disabling `optics-text` completely on headless/WASI targets**:
  Prevents callers from sharing FreeType/HarfBuzz shaping logic with
  explicitly supplied font assets.

## Consequences

- Default desktop and Android builds keep unchanged system font
  discovery (`auto` selects Fontconfig/DirectWrite/CoreText/Android).
- Sandboxed, deterministic CI and future WASI builds can compile
  `optics-text` with zero system font dependencies and rely strictly on
  application-registered memory fonts.

## References

- [ADR-0228: Custom font fallback chains and unregistration](0228-custom-font-fallback-chains-and-unregistration.md)
- [ADR-0174: Core purity boundary](0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md)
- [ADR index](index.md)
