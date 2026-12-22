#!/usr/bin/env python3
"""Mechanical checks for library purity and public packaging red-lines.

1. Shared-library translation units under `libs/` may not write to stdout.
   Diagnostics go to stderr; stdout belongs to the application or IPC wire.
2. `libs/gfx` and `libs/ui` may not reference retired branded OS materials or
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
   full and the compositor receives whole-surface damage. And no window
   source damages a `wl_surface` itself: the Vulkan WSI owns the swapchain
   surface's commits and damages it from `VkPresentRegionsKHR`, so a second
   channel can only widen what the compositor repaints.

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
    r"|#\s*include\s*[<\"]optics/material(?:\.h|/)"
    r"|OPTICS_(?:UI|GFX)_[A-Z0-9_]*"
    r"(?:LIQUID_GLASS|FROSTED|ACRYLIC|MICA)[A-Z0-9_]*",
    re.IGNORECASE,
)
# The same family, but only where a *public name* would carry it. Used to
# keep the leak-out-of-the-API check narrow: a legitimate word such as
# "acrylic-free" in prose is stripped before matching anyway.
RETIRED_MOTION_RE = re.compile(
    r"optics_motion_"
    r"|OPTICS_MOTION_"
    r"|#\s*include\s*[<\"]optics/motion(?:\.h|/)"
)

# Rule 6 (ADR-0205). The begin-frame call is matched as a call, so the
# descriptor type `optics_gfx_frame_begin_desc` and prose naming the function
# (stripped anyway) cannot fail the rule.
WINDOW_BEGIN_FRAME_RE = re.compile(r"(?<![A-Za-z0-9_])optics_gfx_surface_begin_frame\s*\(")
WINDOW_BEGIN_FRAME_OWNER = Path("libs/window/src/frame_mailbox.c")
WSI_SURFACE_DAMAGE_RE = re.compile(r"(?<![A-Za-z0-9_])wl_surface_damage(?:_buffer)?\s*\(")
WINDOW_SUFFIXES = {".c", ".h", ".m"}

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
BOUNDARY_SUFFIXES = {".c", ".h", ".slang", ".glsl", ".comp", ".frag", ".vert"}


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


def check_file(path: Path, pattern: re.Pattern[str], message: str) -> list[str]:
    raw = path.read_text(encoding="utf-8", errors="replace")
    code = strip_comments_and_literals(raw)
    errors: list[str] = []
    for match in pattern.finditer(code):
        errors.append(f"{path.relative_to(ROOT)}:{line_of(code, match.start())}: {message}")
    return errors


def library_sources(subdir: Path) -> list[Path]:
    """Every source file under `subdir` the boundary rules apply to."""
    return sorted(
        p for p in subdir.rglob("*") if p.is_file() and p.suffix in BOUNDARY_SUFFIXES
    )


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

    for path in sorted((ROOT / "libs").glob("*/src/**/*.c")):
        errors += check_file(path, STDOUT_RE, "shared library writes to stdout")

    for path in library_sources(ROOT / "libs" / "gfx"):
        errors += check_file(path, MATERIAL_RE, "gfx references a branded OS material")
    for path in library_sources(ROOT / "libs" / "ui"):
        errors += check_file(path, MATERIAL_RE, "ui references a branded OS material")

    for path in library_sources(ROOT / "libs"):
        errors += check_file(
            path,
            RETIRED_MOTION_RE,
            "references retired top-level motion library (use <optics/ui/motion.h>)",
        )

    window_sources = sorted(
        p for p in (ROOT / "libs" / "window").rglob("*")
        if p.is_file() and p.suffix in WINDOW_SUFFIXES
    )
    for path in window_sources:
        if path.relative_to(ROOT) != WINDOW_BEGIN_FRAME_OWNER:
            errors += check_file(
                path,
                WINDOW_BEGIN_FRAME_RE,
                "window presenter begins a frame without recording its damage: "
                "use optics_window_frame_begin (ADR-0205)",
            )
        errors += check_file(
            path,
            WSI_SURFACE_DAMAGE_RE,
            "window source damages a wl_surface: the Vulkan WSI owns swapchain-surface "
            "damage via VkPresentRegionsKHR (ADR-0205)",
        )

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

    # Rule 7 (ADR-0212): libraries above gfx must remain graphics-API-agnostic
    # and never include Vulkan, Direct3D 12, or Metal headers.
    for mod in ("text", "ui", "window", "app"):
        mod_root = ROOT / "libs" / mod
        if not mod_root.is_dir():
            continue
        for path in sorted(mod_root.rglob("*")):
            if path.is_file() and path.suffix in {".c", ".h", ".m", ".mm"}:
                text = path.read_text(encoding="utf-8", errors="replace")
                for m in UPPER_GPU_API_INCLUDE_RE.finditer(text):
                    line = text.count("\n", 0, m.start()) + 1
                    errors.append(
                        f"{path.relative_to(ROOT)}:{line}: graphics-API header forbidden above libs/gfx (ADR-0212): {m.group(0).strip()}"
                    )
    return errors


UPPER_GPU_API_INCLUDE_RE = re.compile(
    r'^\s*#\s*(?:include|import)\s*[<"](?:vulkan/vulkan[^>"]*|optics/gfx/vulkan\.h|d3d12\.h|Metal/Metal\.h)[>"]',
    re.MULTILINE,
)


# Spellings the branded-material boundary must reject. Each one is a shape the
# retired surface actually took, or a rename a future reintroduction would
# plausibly choose. A pattern that misses any of them is a toothless
# declaration (docs/dev/standards/adr.md).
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
    # The removed public header.
    '#include <optics/material.h>',
    '#include <optics/material/mica.h>',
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
    for text in (
        "wl_surface_damage_buffer(pl->surface, 0, 0, INT32_MAX, INT32_MAX);",
        "wl_surface_damage(surface, x, y, w, h);",
    ):
        if not WSI_SURFACE_DAMAGE_RE.search(text):
            errors.append(f"WSI_SURFACE_DAMAGE_RE misses {text!r}")
    for text in ("wl_surface_commit(pl->surface);", "wl_surface_damage_count = 0;"):
        if WSI_SURFACE_DAMAGE_RE.search(text):
            errors.append(f"WSI_SURFACE_DAMAGE_RE over-matches {text!r}")
    if not (ROOT / WINDOW_BEGIN_FRAME_OWNER).is_file():
        errors.append(f"{WINDOW_BEGIN_FRAME_OWNER} (the begin-frame owner) does not exist")

    # Rule 7 matcher (ADR-0212): graphics-API headers forbidden above libs/gfx.
    for text in (
        "#include <vulkan/vulkan.h>",
        "#include <vulkan/vulkan_wayland.h>",
        "#include <optics/gfx/vulkan.h>",
        '#include "d3d12.h"',
        "#import <Metal/Metal.h>",
    ):
        if not UPPER_GPU_API_INCLUDE_RE.search(text):
            errors.append(f"UPPER_GPU_API_INCLUDE_RE misses {text!r}")
    for text in (
        "#include <optics/gfx.h>",
        "#include <optics/gfx/core.h>",
        "#include <optics/gfx/canvas.h>",
    ):
        if UPPER_GPU_API_INCLUDE_RE.search(text):
            errors.append(f"UPPER_GPU_API_INCLUDE_RE over-matches {text!r}")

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
            "library purity self-test ok: every branded-material spelling and window "
            "damage bypass is rejected, prose and unrelated identifiers are not"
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
