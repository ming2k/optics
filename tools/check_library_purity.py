#!/usr/bin/env python3
"""Check Optics library boundaries and public headers.

Run --self-test to exercise the same checks on synthetic source snippets.
Meson separately verifies the configured header installation plan.
"""

from __future__ import annotations

import posixpath
import re
import sys
from pathlib import Path

from c_source import is_library_test, strip_comments

ROOT = Path(__file__).resolve().parent.parent

STDOUT_RE = re.compile(
    r"(?<![A-Za-z0-9_])(?:printf|puts|putchar)\s*\("
    r"|fprintf\s*\(\s*stdout\b"
    r"|fputs\s*\([^,;]+,\s*stdout\b"
    r"|fwrite\s*\([^;]+,\s*stdout\b"
)

# Match identifier fragments such as optics_gfx_effect_liquid_glass (ADR-0183).
MATERIAL_RE = re.compile(
    r"(?:optics|portico)_material"
    r"|prism_"
    r"|liquid_glass"
    r"|frosted_glass"
    r"|frosted_vibrancy"
    r"|acrylic"
    r"|\bmica\b"
    r"|mica_[a-z0-9_]"
    r"|_mica\b"
    r"|(?:OPTICS|PORTICO)_(?:UI|GFX)_[A-Z0-9_]*"
    r"(?:LIQUID_GLASS|FROSTED|ACRYLIC|MICA)[A-Z0-9_]*",
    re.IGNORECASE,
)
RETIRED_MOTION_RE = re.compile(r"optics_motion_|OPTICS_MOTION_")
FONT_ADAPTERS = {
    Path(f"libs/text/src/txt_platform_font_{name}.c")
    for name in ("android", "coretext", "directwrite", "fontconfig")
}
LIBC_ALLOC_RE = re.compile(
    r"(?<![\w.>])(?:malloc|calloc|realloc|aligned_alloc|strdup|strndup|free)\s*\)*\s*\("
)

SOURCE_SUFFIXES = {".c", ".h", ".m", ".mm"}

PUBLIC_SYMBOL_DECL_RE = re.compile(
    r"\b(?:OPTICS|PORTICO)_[A-Z]+_(?:API|INLINE)\b[^;{]*?\b(?:optics|portico)_[a-z]+_[a-z0-9_]+\s*\("
)
FORBIDDEN_LIB_DIRS = ("svg", "scene", "material", "motion", "window", "ui", "app")
SHADER_SUFFIXES = {".slang", ".glsl", ".comp", ".frag", ".vert"}
BOUNDARY_SUFFIXES = SOURCE_SUFFIXES | SHADER_SUFFIXES

INCLUDE_RE = re.compile(r'^[ \t]*(#)\s*(?:include|import)\s*[<"]([^>"]+)[>"]', re.MULTILINE)
GPU_HEADER_RE = re.compile(
    r"vulkan/.*|optics/gfx/vulkan\.h|d3d12\.h|d3dcommon\.h|dxgi(?:1_[0-9])?\.h|Metal/.*|webgpu/webgpu\.h"
)
# Both public includes and shared library link inputs use the transitive graph.
LIBRARY_DEPENDENCIES = {
    "gfx": set(),
    "text": {"gfx"},
}
MODULE_HEADER_RE = re.compile(r"(optics|portico)/([a-z]+)(?:\.h$|/)")
RETIRED_PREFIX_RE = re.compile(r"\boptics_(?:ui|window|app)(?:_|\b)", re.IGNORECASE)


def line_of(text: str, offset: int) -> int:
    return text.count("\n", 0, offset) + 1


def check_source(rel: Path, raw: str) -> list[str]:
    """Check a repository-relative source."""
    errors: list[str] = []
    umbrella = rel.parts[0] == "include"
    public = umbrella or (len(rel.parts) > 3 and rel.parts[2] == "include")
    if public and rel.suffix in SHADER_SUFFIXES:
        errors.append(f"{rel}: shader source must not live in public include/ (ADR-0210)")

    code = strip_comments(raw)
    if public and rel.suffix == ".h" and PUBLIC_SYMBOL_DECL_RE.search(code):
        if 'extern "C"' not in strip_comments(raw, keep_strings=True):
            errors.append(f'{rel}: declares public symbols without an extern "C" guard')
    mod = "optics" if umbrella else rel.parts[1]

    def reject(pattern: re.Pattern[str], message: str) -> None:
        for match in pattern.finditer(code):
            errors.append(f"{rel}:{line_of(code, match.start())}: {message}")

    reject(RETIRED_PREFIX_RE, "retired window, UI or app namespace")
    reject(RETIRED_MOTION_RE, "retired motion namespace")
    reject(MATERIAL_RE, f"{mod} references a branded OS material")
    # Tests follow their library's include boundaries. Only production
    # sources implement the shared library's I/O and allocation contracts.
    production = rel.suffix in SOURCE_SUFFIXES and not is_library_test(rel)
    if production:
        reject(STDOUT_RE, "shared library writes to stdout")
        # Platform font matches are created and destroyed by the same adapter.
        if (mod == "text" or rel == Path("libs/context_alloc.h")) and rel not in FONT_ADAPTERS:
            reject(LIBC_ALLOC_RE, "route context storage through the device allocator (ADR-0135)")
    # Shared private headers may use only the base library.
    if umbrella:
        allowed = set(LIBRARY_DEPENDENCIES)
    else:
        allowed = {"gfx"} if rel.parent == Path("libs") else LIBRARY_DEPENDENCIES.get(mod, ())
    # Read quoted paths from raw text, but ignore directives inside comments.
    for match in INCLUDE_RE.finditer(raw):
        if code[match.start(1)] != "#":
            continue
        header = posixpath.normpath(match.group(2).replace("\\", "/"))
        # Resolve relative includes from the including file. A sibling's
        # private headers must not bypass the public dependency graph.
        target = Path(posixpath.normpath((rel.parent / header).as_posix()))
        if target.is_absolute() or target.parts[:1] == ("..",):
            errors.append(f"{rel}:{line_of(raw, match.start())}: "
                          f"use installed headers between projects: {header}")
            continue
        if len(target.parts) >= 4 and target.parts[0] == "libs" and target.parts[1] != mod:
            sibling = target.parts[1]
            if sibling in LIBRARY_DEPENDENCIES:
                if target.parts[2] != "include":
                    errors.append(f"{rel}:{line_of(raw, match.start())}: "
                                  f"private {sibling} header outside its library: {header}")
                    continue
                header = "/".join(target.parts[3:])
        module = MODULE_HEADER_RE.match(header)
        owner = module.group(2) if module else None
        if mod != "gfx" and GPU_HEADER_RE.fullmatch(header):
            reason = "graphics-API header forbidden above gfx (ADR-0212)"
        elif header.startswith("portico/"):
            reason = "Optics cannot depend on Portico"
        elif owner in FORBIDDEN_LIB_DIRS:
            reason = "retired library header"
        elif header == "optics/optics.h":
            reason = "the umbrella header is for consumers (ADR-0166)"
        elif owner in LIBRARY_DEPENDENCIES and owner != mod and owner not in allowed:
            reason = f"{mod} cannot depend on {owner} (ADR-0166)"
        else:
            continue
        errors.append(f"{rel}:{line_of(raw, match.start())}: {reason}: {header}")
    return errors


def check_tree() -> list[str]:
    errors: list[str] = []
    for root in (ROOT / "libs", ROOT / "include"):
        for path in sorted(root.rglob("*")):
            if path.suffix in BOUNDARY_SUFFIXES and path.is_file():
                raw = path.read_text(encoding="utf-8", errors="replace")
                errors += check_source(path.relative_to(ROOT), raw)

    for mod in LIBRARY_DEPENDENCIES:
        headers = ROOT / "libs" / mod / "include"
        if not (headers / "optics" / (mod + ".h")).is_file():
            errors.append(f"{headers.relative_to(ROOT)}: missing <optics/{mod}.h>")
        for header in headers.rglob("*.h"):
            if not header.is_relative_to(headers / "optics"):
                errors.append(f"{header.relative_to(ROOT)}: wrong public header namespace")
    for mod in FORBIDDEN_LIB_DIRS:
        if (ROOT / "libs" / mod).exists():
            errors.append(f"libs/{mod}: retired top-level library must not exist in the core stack")
    return errors


# ADR-0183 requires positive and negative examples for the material boundary.
MUST_MATCH = (
    "#include <optics/material.h>",
    "optics_material_liquid_glass_filter_create",
    "optics_material_version",
    "prism_apply",
    "prism_liquid_glass_apply",
    "prism_acrylic_apply",
    "liquid_glass",
    "liquid_glass.comp.slang",
    "frosted_glass",
    "frosted_vibrancy",
    "mica.comp.slang",
    "optics_gfx_effect_liquid_glass",
    "optics_gfx_effect_frosted_glass",
    "portico_ui_style_liquid_glass_apply",
    "liquid_glass_apply",
    "acrylic_warmth",
    "mica_surface",
    "mica_blur",
    "PORTICO_UI_MATERIAL_MICA",
    "PORTICO_UI_MATERIAL_LIQUID_GLASS",
    "OPTICS_GFX_EFFECT_LIQUID_GLASS",
    "OPTICS_GFX_MICA_STRENGTH",
)

MUST_NOT_MATCH = (
    "optics_gfx_effect_blur",
    "optics_gfx_effect_shadow",
    "critical_section",
    "medical_imaging",
    "metrics",
    "acropolis",
    "formica",
    "optics_gfx_bindless_register_storage_buffer",
)


def self_test() -> list[str]:
    errors: list[str] = []

    def expect_rejected(path: Path, source: str) -> None:
        if path.suffix not in BOUNDARY_SUFFIXES or not check_source(path, source):
            errors.append(f"{path}: accepted {source!r}")

    gfx = Path("libs/gfx/src/test.c")
    errors += check_source(Path("libs/context_alloc.h"), "#include <optics/gfx/core.h>")
    expect_rejected(Path("libs/context_alloc.h"), "#include <portico/ui.h>")
    expect_rejected(Path("libs/context_alloc.h"), "malloc(size);")
    expect_rejected(Path("libs/text/src/txt_platform_font_other.c"), "free(ptr);")
    expect_rejected(Path("libs/text/src/cache.h"), "(free)(p);")
    errors += check_source(Path("libs/text/src/txt_platform_font_fontconfig.c"), "free(path);")
    errors += check_source(Path("libs/gfx/tests/bench/bench.c"), 'puts("report");')
    expect_rejected(Path("libs/gfx/src/tests/helper.c"), 'puts("report");')
    expect_rejected(Path("libs/gfx/tests/test.c"), "#include <optics/text.h>")
    expect_rejected(Path("libs/text/tests/test.c"), "#include <optics/gfx/vulkan.h>")
    expect_rejected(Path("include/optics/optics.h"), "#include <portico/window.h>")
    for text in MUST_MATCH:
        expect_rejected(gfx, text)
    for text in MUST_NOT_MATCH:
        errors += check_source(gfx, text)
    errors += check_source(gfx, '/* liquid_glass */ const char *s = "liquid_glass";')

    # Shader code is scanned in libs/ and forbidden in both public trees.
    shader = Path("libs/gfx/src/test.slang")
    errors += check_source(shader, "void main() {}")
    expect_rejected(shader, "void liquid_glass_apply() {}")
    for root in (Path("include"), Path("libs/gfx/include")):
        expect_rejected(root / "optics/test.slang", "")
        header = root / "optics/test.h"
        declaration = "OPTICS_GFX_API void optics_gfx_test(void);"
        expect_rejected(header, '/* extern "C" */ ' + declaration)
        errors += check_source(header, 'extern "C" { ' + declaration + ' }')

    for directive in (
        "#include <optics/text.h>",
        "#include <portico/window.h>",
        "#include <optics/optics.h>",
        "#include <optics/motion.h>",
        '#include "../../../../portico/libs/ui/src/internal.h"',
        "void optics_ui_old_name(void);",
        "int optics_motion_frame;",
        'puts("debug");',
    ):
        expect_rejected(gfx, directive)
        errors += check_source(gfx, f"/*\n{directive}\n*/")
    text = Path("libs/text/src/shape.c")
    for directive in (
        "#include <portico/portico.h>",
        "#include <optics/window.h>",
        "#include <portico/ui/motion.h>",
        "#include <vulkan/vulkan.h>",
        '#include "../../gfx/src/core/platform.h"',
        '#include "../../gfx/include/optics/gfx/vulkan.h"',
    ):
        expect_rejected(text, directive)
    errors += check_source(gfx, "#include <vulkan/vulkan.h>")
    errors += check_source(text, '#include "../../gfx/include/optics/gfx/core.h"')
    return errors


def main() -> int:
    testing = "--self-test" in sys.argv[1:]
    label = "library purity self-test" if testing else "library purity"
    errors = self_test() if testing else check_tree()
    if errors:
        print(f"{label} failed:", file=sys.stderr)
        for error in errors:
            print(f"  - {error}", file=sys.stderr)
        return 1
    print(f"{label} ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
