#!/usr/bin/env python3
"""Mechanical checks for library purity and public packaging red-lines.

1. Shared-library translation units under `libs/` may not write to stdout.
   Diagnostics go to stderr; stdout belongs to the application or IPC wire.
2. Libraries may not reference retired branded OS materials or
   `optics_material_*` symbols, and no library may reference the retired
   top-level `motion` library or keep retired library directories.
3. Every public header / shader snippet under `include/` and `libs/*/include/`
   must be listed in `install_headers(...)` in its owning `meson.build`, so
   `meson install` can never ship a broken include tree.
4. Every public header declaring `OPTICS_<MOD>_API` or `OPTICS_<MOD>_INLINE`
   symbols must carry an `extern "C"` guard for C++ consumers.

5. No `.slang` or other shader source files may be placed under `include/` or
   `libs/*/include/`: Slang is strictly an internal build-time implementation
   detail of `libs/gfx`, never part of the installed public ABI.

6. Window presenters describe their damage to gfx (ADR-0205). Under
   `libs/window`, a frame begins only through `optics_window_frame_begin`
   (`frame_mailbox.c`), which records the presenter's damage in the surface's
   ledger; a direct `optics_gfx_surface_begin_frame` records every frame as
   full and the compositor receives whole-surface damage. Vulkan WSI owns
   all swapchain buffer attachment and damage. Only the dedicated cursor
   surface may attach and damage its own wl_shm images (ADR-0217).

7. Graphics API headers stay in gfx. Optics includes follow the library graph.

Comments and string/character literals are stripped before matching so a
comment that *describes* the rule cannot fail the rule.

Matching rules (ADR-0183). The boundary regexes match the branded-material
*family* rather than whole words, because the retired names reappear as
identifier fragments: `optics_gfx_effect_liquid_glass`,
`OPTICS_UI_MATERIAL_MICA`, `liquid_glass_apply`. A `\\b`-anchored pattern of
the bare name catches none of them, which is how the boundary was nominally
enforced while being trivially bypassable. `--self-test` pins every one of
those spellings against the matchers, so the gate fails when it stops
detecting what it claims to detect.

Shader sources under `libs/` are scanned too: a branded material's algorithm
lives in its `.comp.slang`, so a gate that only reads `.c`/`.h` cannot see the
thing it forbids.
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

STDOUT_RE = re.compile(
    r"(?<![A-Za-z0-9_])(?:printf|puts|putchar)\s*\("
    r"|fprintf\s*\(\s*stdout\b"
    r"|fputs\s*\([^,;]+,\s*stdout\b"
    r"|fwrite\s*\([^;]+,\s*stdout\b"
)

# Branded OS surface materials and the retired material library. Matched as
# identifier fragments, in any case, so a renamed or prefixed spelling cannot
# slip through. See the module docstring for why the anchoring matters.
MATERIAL_RE = re.compile(
    r"optics_material"
    r"|prism_"
    r"|liquid_glass"
    r"|frosted_glass"
    r"|frosted_vibrancy"
    r"|acrylic"
    r"|\bmica\b"
    r"|mica_[a-z0-9_]"
    r"|_mica\b"
    r"|OPTICS_(?:UI|GFX)_[A-Z0-9_]*"
    r"(?:LIQUID_GLASS|FROSTED|ACRYLIC|MICA)[A-Z0-9_]*",
    re.IGNORECASE,
)
RETIRED_MOTION_RE = re.compile(r"optics_motion_|OPTICS_MOTION_")


# Match whole identifiers, including address-taking and parenthesized calls.
# Comments and literals have already been stripped when these run.
WINDOW_BEGIN_FRAME_RE = re.compile(r"\boptics_gfx_surface_begin_frame\b")
WINDOW_BEGIN_FRAME_OWNER = Path("libs/window/src/frame/frame_mailbox.c")
SURFACE_WRITE_RE = re.compile(r"\bwl_surface_(?:attach|damage(?:_buffer)?)\b")
CURSOR_SURFACE_OWNER = Path("libs/window/src/wayland/cursor.c")
CURSOR_TARGET_RE = re.compile(r"\s*\(\s*target\s*->\s*cursor_surface\s*,")
CURSOR_MEMBER_RE = re.compile(r"(?:->|\.)\s*cursor_surface\b")
WINDOW_SURFACE_MEMBER_RE = re.compile(r"(?:->|\.)\s*surface\b")
SOURCE_SUFFIXES = {".c", ".h", ".m", ".mm"}

PUBLIC_SYMBOL_DECL_RE = re.compile(
    r"\bOPTICS_[A-Z]+_(?:API|INLINE)\b[^;{]*?\boptics_[a-z]+_[a-z0-9_]+\s*\("
)
INSTALL_HEADERS_BLOCK_RE = re.compile(r"install_headers\s*\((.*?)\)", re.DOTALL)
STRING_LITERAL_RE = re.compile(r"'([^']+)'")

# Retired top-level library directories. Their absence is structural: a
# resurrected `libs/material` reintroduces the whole retired surface at once.
FORBIDDEN_LIB_DIRS = ("svg", "scene", "material", "motion")

# Source suffixes the boundary rules apply to. `.slang` is not optional: it is
# where a surface material's algorithm actually lives.
BOUNDARY_SUFFIXES = SOURCE_SUFFIXES | {".slang", ".glsl", ".comp", ".frag", ".vert"}


def strip_comments_and_literals(text: str) -> str:
    """Replace comments and string/char literals with spaces, preserving lines."""
    out: list[str] = []
    i = 0
    state = "code"
    while i < len(text):
        ch = text[i]
        nxt = text[i + 1] if i + 1 < len(text) else ""
        if state == "code":
            if ch == "/" and nxt == "/":
                state = "line"
                out.extend("  ")
                i += 2
                continue
            if ch == "/" and nxt == "*":
                state = "block"
                out.extend("  ")
                i += 2
                continue
            if ch == '"':
                state = "string"
                out.append(" ")
                i += 1
                continue
            if ch == "'":
                state = "char"
                out.append(" ")
                i += 1
                continue
            out.append(ch)
            i += 1
            continue
        if state == "line":
            if ch == "\n":
                state = "code"
                out.append("\n")
            else:
                out.append(" ")
            i += 1
            continue
        if state == "block":
            if ch == "*" and nxt == "/":
                state = "code"
                out.extend("  ")
                i += 2
                continue
            out.append("\n" if ch == "\n" else " ")
            i += 1
            continue
        # string / char
        if ch == "\\" and i + 1 < len(text):
            out.extend("  ")
            i += 2
            continue
        if (state == "string" and ch == '"') or (state == "char" and ch == "'"):
            state = "code"
            out.append(" ")
            i += 1
            continue
        out.append("\n" if ch == "\n" else " ")
        i += 1
    return "".join(out)


def line_of(text: str, offset: int) -> int:
    return text.count("\n", 0, offset) + 1


INCLUDE_RE = re.compile(r'^[ \t]*(#)\s*(?:include|import)\s*[<"]([^>"]+)[>"]', re.MULTILINE)
GPU_HEADER_RE = re.compile(r"vulkan/.*|optics/gfx/vulkan\.h|d3d12\.h|Metal/.*")
# Public includes can use the transitive dependencies exported by Meson.
HEADER_DEPENDENCIES = {
    "gfx": set(),
    "text": {"gfx"},
    "window": {"gfx"},
    "ui": {"gfx", "text"},
    "app": {"gfx", "text", "window", "ui"},
}
MODULE_HEADER_RE = re.compile(r"optics/([a-z]+)(?:\.h$|/)")


def check_source(path: Path, raw: str) -> list[str]:
    rel = path.relative_to(ROOT)
    mod = rel.parts[1]
    code = strip_comments_and_literals(raw)
    errors: list[str] = []

    def reject(pattern: re.Pattern[str], message: str) -> None:
        for match in pattern.finditer(code):
            errors.append(f"{rel}:{line_of(code, match.start())}: {message}")

    reject(RETIRED_MOTION_RE, "use <optics/ui/motion.h> instead of the retired motion library")
    reject(MATERIAL_RE, f"{mod} references a branded OS material")
    if path.suffix in SOURCE_SUFFIXES:
        reject(STDOUT_RE, "shared library writes to stdout")
    if mod == "window" and path.suffix in SOURCE_SUFFIXES:
        if rel != WINDOW_BEGIN_FRAME_OWNER:
            reject(WINDOW_BEGIN_FRAME_RE, "use optics_window_frame_begin to record damage (ADR-0205)")
        if rel == CURSOR_SURFACE_OWNER:
            reject(WINDOW_SURFACE_MEMBER_RE, "keep the window surface out of cursor.c (ADR-0217)")
        else:
            reject(CURSOR_MEMBER_RE, "cursor.c owns the cursor surface (ADR-0217)")
        for match in SURFACE_WRITE_RE.finditer(code):
            if rel == CURSOR_SURFACE_OWNER and CURSOR_TARGET_RE.match(code, match.end()):
                continue
            errors.append(
                f"{rel}:{line_of(code, match.start())}: "
                "WSI owns swapchain buffers and damage (ADR-0205, ADR-0217)"
            )

    # Read quoted paths from raw text, but ignore directives inside comments.
    for match in INCLUDE_RE.finditer(raw):
        if code[match.start(1)] != "#":
            continue
        header = match.group(2)
        module = MODULE_HEADER_RE.match(header)
        owner = module.group(1) if module else None
        if mod != "gfx" and GPU_HEADER_RE.fullmatch(header):
            reason = "graphics-API header forbidden above gfx (ADR-0212)"
        elif owner in FORBIDDEN_LIB_DIRS:
            reason = "retired library header"
        elif header == "optics/optics.h":
            reason = "the umbrella header is for consumers (ADR-0166)"
        elif owner in HEADER_DEPENDENCIES and owner != mod and owner not in HEADER_DEPENDENCIES.get(mod, ()):
            reason = f"{mod} cannot depend on {owner} (ADR-0166)"
        else:
            continue
        errors.append(f"{rel}:{line_of(raw, match.start())}: {reason}: {header}")
    return errors


def installed_header_paths(meson_file: Path) -> set[str]:
    text = meson_file.read_text(encoding="utf-8")
    installed: set[str] = set()
    for block in INSTALL_HEADERS_BLOCK_RE.findall(text):
        for literal in STRING_LITERAL_RE.findall(block):
            if literal.startswith("include/"):
                installed.add(literal)
    return installed


def check_installed_headers() -> list[str]:
    errors: list[str] = []

    root_installed = installed_header_paths(ROOT / "meson.build")
    for path in sorted((ROOT / "include").rglob("*")):
        if not path.is_file() or path.suffix not in {".h", ".slang"}:
            continue
        rel = path.relative_to(ROOT).as_posix()
        if rel not in root_installed:
            errors.append(f"{rel}: public header missing from meson.build install_headers()")

    # Rebuild each library path from its name: MSYS2's Python joins iterdir()
    # children with a backslash while rglob() yields forward slashes, and
    # relative_to() then sees two unrelated paths.
    for name in sorted(p.name for p in (ROOT / "libs").iterdir() if p.is_dir()):
        lib_dir = ROOT / "libs" / name
        meson_file = lib_dir / "meson.build"
        inc_dir = lib_dir / "include"
        if not meson_file.is_file() or not inc_dir.is_dir():
            continue
        lib_installed = installed_header_paths(meson_file)
        for path in sorted(inc_dir.rglob("*")):
            if not path.is_file() or path.suffix not in {".h", ".slang"}:
                continue
            rel = path.relative_to(lib_dir).as_posix()
            if rel not in lib_installed:
                errors.append(
                    f"{path.relative_to(ROOT)}: public header missing from "
                    f"{meson_file.relative_to(ROOT)} install_headers()"
                )
    return errors


def check_extern_c_guards() -> list[str]:
    errors: list[str] = []
    headers = list((ROOT / "include").rglob("*.h")) + list((ROOT / "libs").glob("*/include/**/*.h"))
    for path in sorted(headers):
        raw = path.read_text(encoding="utf-8", errors="replace")
        code = strip_comments_and_literals(raw)
        if PUBLIC_SYMBOL_DECL_RE.search(code) and 'extern "C"' not in raw:
            errors.append(
                f"{path.relative_to(ROOT)}: declares public symbols without an extern \"C\" guard"
            )
    return errors


def check_tree() -> list[str]:
    """Every rule that reads the working tree. `--self-test` uses the same
    matchers, so the pair cannot drift."""
    errors: list[str] = []

    for path in sorted((ROOT / "libs").rglob("*")):
        if path.suffix in BOUNDARY_SUFFIXES and path.is_file():
            errors += check_source(path, path.read_text(encoding="utf-8", errors="replace"))

    for forbidden_mod in FORBIDDEN_LIB_DIRS:
        if (ROOT / "libs" / forbidden_mod).exists():
            errors.append(
                f"libs/{forbidden_mod}: retired top-level library must not exist in the core stack"
            )

    # Public include trees must not ship shader sources (.slang/.glsl):
    # Slang is an internal build-time implementation detail of libs/gfx.
    for inc_root in [ROOT / "include", *sorted((ROOT / "libs").glob("*/include"))]:
        if not inc_root.is_dir():
            continue
        for path in sorted(inc_root.rglob("*")):
            if path.is_file() and path.suffix in {".slang", ".glsl", ".comp", ".frag", ".vert"}:
                errors.append(
                    f"{path.relative_to(ROOT)}: shader source must not live in public include/"
                )

    errors += check_installed_headers()
    errors += check_extern_c_guards()

    return errors


# Spellings the branded-material boundary must reject. Each one is a shape the
# retired surface actually took, or a rename a future reintroduction would
# plausibly choose. A pattern that misses any of them is a toothless
# declaration (docs/governance.md#evidence-and-invariants).
MUST_MATCH = (
    # The retired library prefix and its symbols.
    "optics_material_liquid_glass_filter_create",
    "optics_material_version",
    "prism_liquid_glass_apply",
    "prism_acrylic_apply",
    # The old shader and file names.
    "liquid_glass",
    "liquid_glass.comp.slang",
    "frosted_glass",
    "frosted_vibrancy",
    "mica.comp.slang",
    # Identifier fragments: the shapes a `\\b`-anchored name-only pattern misses.
    "optics_gfx_effect_liquid_glass",
    "optics_gfx_effect_frosted_glass",
    "optics_ui_style_liquid_glass_apply",
    "liquid_glass_apply",
    "acrylic_warmth",
    "mica_surface",
    "mica_blur",
    # Enum / macro spellings, which the C ABI leaked before ADR-0174.
    "OPTICS_UI_MATERIAL_MICA",
    "OPTICS_UI_MATERIAL_LIQUID_GLASS",
    "OPTICS_GFX_EFFECT_LIQUID_GLASS",
    "OPTICS_GFX_MICA_STRENGTH",
)

# Text the boundary must NOT reject, so the rule stays a boundary and not a
# keyword ban on prose or on unrelated identifiers.
MUST_NOT_MATCH = (
    "optics_gfx_effect_blur",
    "optics_gfx_effect_shadow",
    "optics_ui_layout_opts",
    "critical_section",
    "medical_imaging",
    "metrics",
    "acropolis",  # contains no boundary token; guards against `acrylic`-like over-match
    "optics_gfx_bindless_register_storage_buffer",
)


def self_test() -> list[str]:
    """Pin both matchers against the spellings above."""
    errors: list[str] = []
    for text in MUST_MATCH:
        if not MATERIAL_RE.search(text):
            errors.append(f"MATERIAL_RE misses a branded-material spelling: {text!r}")
    for text in MUST_NOT_MATCH:
        match = MATERIAL_RE.search(text)
        if match:
            errors.append(
                f"MATERIAL_RE over-matches {text!r} at {match.group(0)!r}; "
                "the rule is a boundary, not a keyword ban"
            )

    # Comments describe the rule; a comment that names a retired material must
    # not fail the rule. This is the property that keeps the error messages and
    # the ADR references writable.
    prose = "/* do not reintroduce liquid_glass here (ADR-0174) */\nint x;\n"
    if MATERIAL_RE.search(strip_comments_and_literals(prose)):
        errors.append("a comment naming a retired material must not fail the rule")
    literal = 'const char *s = "liquid_glass";\n'
    if MATERIAL_RE.search(strip_comments_and_literals(literal)):
        errors.append("a string literal naming a retired material must not fail the rule")

    # Rule 6 matchers (ADR-0205): the call shapes a presenter would write, and
    # the neighbouring identifiers that must stay legal.
    for text in (
        "optics_gfx_surface_begin_frame(surface, nullptr, &frame);",
        "r = optics_gfx_surface_begin_frame (s, &desc, &f);",
    ):
        if not WINDOW_BEGIN_FRAME_RE.search(text):
            errors.append(f"WINDOW_BEGIN_FRAME_RE misses {text!r}")
    for text in (
        "optics_window_frame_begin(surface, &dmg, &frame);",
        "optics_gfx_frame_begin_desc desc = OPTICS_GFX_FRAME_BEGIN_DESC_INIT;",
        "my_optics_gfx_surface_begin_frame(s);",
    ):
        if WINDOW_BEGIN_FRAME_RE.search(text):
            errors.append(f"WINDOW_BEGIN_FRAME_RE over-matches {text!r}")
    cursor = ROOT / CURSOR_SURFACE_OWNER
    presenter = ROOT / "libs/window/src/wayland/presenter.c"
    errors += check_source(presenter, "wl_surface_commit(pl->surface); wl_surface_damage_count = 0;")
    errors += check_source(presenter, '/* wl_surface_damage */ const char *s = "wl_surface_attach";')
    for name in ("wl_surface_attach", "wl_surface_damage", "wl_surface_damage_buffer"):
        allowed = f"{name} /* cursor */ (target -> cursor_surface, 0, 0, w, h);"
        errors += check_source(cursor, allowed)
        for file, code in (
            (presenter, allowed),
            (presenter, f"{name}(pl->surface, 0, 0, w, h);"),
            (cursor, f"{name}(pl->surface, 0, 0, w, h);"),
            (cursor, f"{name}(surface, 0, 0, w, h);"),
            (cursor, f"{name}(target->cursor_surface_other, 0, 0, w, h);"),
            (cursor, f"auto indirect = &{name};"),
            (cursor, f"({name})(pl->surface, 0, 0, w, h);"),
        ):
            if not check_source(file, code):
                errors.append(f"{file} permits an unowned surface write: {code!r}")
    if not check_source(presenter, "pl->mouse.cursor_surface = pl->surface;"):
        errors.append("cursor surface assignment escaped its owner")
    if not check_source(cursor, "target->cursor_surface = pl->surface;"):
        errors.append("cursor backend can alias the window surface")
    if not cursor.is_file():
        errors.append(f"{CURSOR_SURFACE_OWNER} (the cursor surface owner) does not exist")
    if not (ROOT / WINDOW_BEGIN_FRAME_OWNER).is_file():
        errors.append(f"{WINDOW_BEGIN_FRAME_OWNER} (the begin-frame owner) does not exist")

    for mod, directive in (
        ("gfx", "#include <optics/text.h>"),
        ("text", '#include "optics/ui/motion.h"'),
        ("window", "#include <optics/text.h>"),
        ("ui", "#include <optics/app.h>"),
        ("gfx", "#include <optics/optics.h>"),
        ("text", "#include <vulkan/vulkan.h>"),
        ("app", "#include <vulkan/vulkan_wayland.h>"),
        ("ui", "#include <optics/gfx/vulkan.h>"),
        ("ui", '#include "d3d12.h"'),
        ("window", "#import <Metal/Metal.h>"),
        ("window", '#include "optics/ui.h"'),
        ("ui", "#include <optics/window/host.h>"),
        ("gfx", '#include "optics/motion.h"'),
        ("gfx", "#include <optics/material.h>"),
        ("ui", '#include "optics/material/surface.h"'),
        ("window", 'puts("debug");'),
        ("window", "int optics_material_frame;"),
        ("text", "void apply_liquid_glass(void);"),
        ("app", "int optics_app_mica;"),
    ):
        path = ROOT / "libs" / mod / "src" / "test.m"
        if path.suffix not in BOUNDARY_SUFFIXES or not check_source(path, directive):
            errors.append(f"{mod} accepts {directive!r}")
        errors += check_source(path, f"/*\n{directive}\n*/")
    for mod, directive in (
        ("gfx", "#include <vulkan/vulkan.h>"),
        ("window", "#include <optics/gfx/core.h>"),
        ("ui", "#include <optics/text.h>"),
        ("app", "#include <optics/gfx/core.h>"),
        ("ui", "#include <optics/ui/motion.h>"),
        ("app", '#include "optics/window.h"\n#include <optics/ui.h>'),
    ):
        errors += check_source(ROOT / "libs" / mod / "test.h", directive)

    # The gate must actually read shader sources, since that is where a
    # branded material's algorithm lives, and public include/ must stay free of
    # shader source files (ADR-0210).
    if ".slang" not in BOUNDARY_SUFFIXES:
        errors.append("BOUNDARY_SUFFIXES must include .slang")
    for inc_root in [ROOT / "include", *sorted((ROOT / "libs").glob("*/include"))]:
        if not inc_root.is_dir():
            continue
        for path in sorted(inc_root.rglob("*")):
            if path.is_file() and path.suffix in {".slang", ".glsl", ".comp", ".frag", ".vert"}:
                errors.append(
                    f"public include/ unexpectedly contains shader source: {path.relative_to(ROOT)}"
                )
    return errors


def main() -> int:
    if "--self-test" in sys.argv[1:]:
        errors = self_test()
        if errors:
            sys.stderr.write("library purity self-test failed:\n")
            for error in errors:
                sys.stderr.write(f"  - {error}\n")
            return 1
        print(
            "library purity self-test ok: branded materials, window frame entry and "
            "cursor surface ownership verified"
        )
        return 0

    errors = check_tree()

    if errors:
        sys.stderr.write("library purity failed:\n")
        for error in errors:
            sys.stderr.write(f"  - {error}\n")
        return 1

    print(
        "library purity ok: no stdout in libs, no branded materials or retired top-level "
        "libraries, all public headers installed with extern \"C\" guards, no shader sources "
        "in public include/, window frames record their damage"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
