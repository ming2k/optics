#!/usr/bin/env python3
"""Cross-native Slang shader compilation gate (ADR-0212).

Reads the canonical `optics_gfx_shaders` inventory from `libs/gfx/meson.build`
and verifies that every internal shader compiles cleanly to all three native
GPU targets from a single Slang source:
  - SPIR-V 1.6 (Linux Vulkan 1.3+, validated with `spirv-val`)
  - DXIL SM 6.6 (Windows Direct3D 12, when `dxc` is available or required)
  - Metal MSL (macOS Metal 3/4)

Running this gate on Linux catches DXIL and MSL incompatibilities immediately
without requiring Windows or macOS hardware.
"""

from __future__ import annotations

import ast
import concurrent.futures
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
MESON_FILE = ROOT / "libs" / "gfx" / "meson.build"
STAGE_MAP = {"vert": "vertex", "frag": "fragment", "comp": "compute"}
SHADER_INC = [
    str(ROOT / "libs" / "gfx" / "src" / "canvas" / "shaders"),
    str(ROOT / "libs" / "gfx" / "src" / "shaders"),
    str(ROOT / "libs" / "gfx" / "include"),
]


def parse_shaders() -> list[tuple[str, str, str, str, list[str]]]:
    text = MESON_FILE.read_text(encoding="utf-8")
    m = re.search(r"optics_gfx_shaders\s*=\s*(\[[\s\S]*?\n\])", text)
    if not m:
        raise RuntimeError(f"could not locate optics_gfx_shaders in {MESON_FILE}")
    raw = m.group(1)
    # Strip Meson '#' line comments before ast.literal_eval.
    cleaned = "\n".join(line.split("#", 1)[0] for line in raw.splitlines())
    entries = ast.literal_eval(cleaned)
    return [(d, stem, ext, out_stem, list(defs)) for d, stem, ext, out_stem, defs in entries]


def compile_one(
    slangc: str,
    spirv_val: str | None,
    td: str,
    target: str,
    extra: list[str],
    entry: tuple[str, str, str, str, list[str]],
) -> tuple[str, str | None]:
    d, stem, ext, out_stem, defs = entry
    src = str(ROOT / "libs" / "gfx" / "src" / d / "shaders" / f"{stem}.{ext}.slang")
    out = os.path.join(td, f"{out_stem}.{ext}.{target}")
    cmd = [
        slangc,
        src,
        "-target",
        target,
        *extra,
        "-entry",
        "main",
        "-stage",
        STAGE_MAP[ext],
        "-o",
        out,
    ]
    for inc in SHADER_INC:
        cmd += ["-I", inc]
    for df in defs:
        cmd += ["-D" + df]

    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        msg = (r.stderr or r.stdout).strip()
        first = next((l for l in msg.splitlines() if "error" in l.lower()), msg.splitlines()[0] if msg else "failed")
        return f"{target}:{out_stem}.{ext}", first

    if target == "spirv" and spirv_val:
        vr = subprocess.run([spirv_val, "--target-env", "vulkan1.3", out], capture_output=True, text=True)
        if vr.returncode != 0:
            msg = (vr.stderr or vr.stdout).strip()
            return f"{target}:{out_stem}.{ext} (spirv-val)", msg.splitlines()[0] if msg else "spirv-val failed"

    if not os.path.isfile(out) or os.path.getsize(out) == 0:
        return f"{target}:{out_stem}.{ext}", "emitted empty shader artifact"

    if target == "metal":
        msl = Path(out).read_text(encoding="utf-8", errors="replace")
        # Reject invalid bare unbounded array parameters in Metal entry signatures
        # (bindless resources must ride the Argument Buffer ParameterBlock).
        for line in msl.splitlines():
            if any(tok in line for tok in ("[[vertex]]", "[[fragment]]", "[[kernel]]")) and "[]" in line:
                return f"{target}:{out_stem}.{ext}", f"invalid bare unbounded array in Metal entry: {line.strip()}"

    return f"{target}:{out_stem}.{ext}", None


def main() -> int:
    slangc = shutil.which("slangc")
    if not slangc:
        sys.stderr.write("check_shader_targets: slangc not found on PATH\n")
        return 1

    spirv_val = shutil.which("spirv-val")
    has_dxc = shutil.which("dxc") is not None
    require_dxil = "--require-dxil" in sys.argv[1:]

    if require_dxil and not has_dxc:
        sys.stderr.write("check_shader_targets: --require-dxil set but dxc not found on PATH\n")
        return 1

    shaders = parse_shaders()
    targets: list[tuple[str, list[str]]] = [
        ("spirv", ["-profile", "spirv_1_6", "-Wno-41012"]),
        ("metal", ["-DOPTICS_GFX_TARGET_METAL=1"]),
    ]
    if has_dxc:
        targets.append(("dxil", ["-profile", "sm_6_6", "-DOPTICS_GFX_TARGET_DXIL=1"]))

    errors: list[str] = []
    with tempfile.TemporaryDirectory(prefix="optics_shader_gate_") as td:
        jobs = [(tgt, extra, entry) for tgt, extra in targets for entry in shaders]
        with concurrent.futures.ThreadPoolExecutor(max_workers=min(8, os.cpu_count() or 4)) as ex:
            futs = [ex.submit(compile_one, slangc, spirv_val, td, tgt, extra, entry) for tgt, extra, entry in jobs]
            for fut in concurrent.futures.as_completed(futs):
                label, err = fut.result()
                if err:
                    errors.append(f"{label}: {err}")

    if errors:
        sys.stderr.write("cross-native shader gate failed:\n")
        for e in sorted(errors):
            sys.stderr.write(f"  - {e}\n")
        return 1

    tgt_names = ", ".join(t for t, _ in targets)
    dxil_note = "" if has_dxc else " (dxil skipped: dxc not on PATH)"
    print(f"shader cross-target gate ok: {len(shaders)} shaders x [{tgt_names}]{dxil_note}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
