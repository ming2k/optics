#!/usr/bin/env python3
"""Check the target platform's Slang shaders (ADR-0212).

Meson passes its host system for cross builds. Standalone runs use the local
platform. Use --target all to check portability across all three shader ABIs.
"""

from __future__ import annotations

import argparse
import ast
import json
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
    directory = ROOT / "libs" / "gfx" / "src" / d
    native = d == "native"
    src = str(directory / f"{stem}.slang" if native else directory / "shaders" / f"{stem}.{ext}.slang")
    out = os.path.join(td, f"{out_stem}.{ext}.{target}")
    cmd = [
        slangc,
        src,
        "-target",
        target,
        *extra,
        "-entry",
        "opticsComposite" if native else "main",
        "-stage",
        STAGE_MAP[ext],
        "-o",
        out,
    ]
    if native and target == "dxil":
        cmd += ["-reflection-json", out + ".json"]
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

    if native and target == "dxil":
        reflection = json.loads(Path(out + ".json").read_text(encoding="utf-8"))
        bindings = [(p["name"], p["binding"]["kind"], p["binding"]["index"]) for p in reflection["parameters"]]
        if bindings != [("commands", "shaderResource", 0), ("pixels", "unorderedAccess", 0)]:
            return f"{target}:{out_stem}.{ext}", "expected root descriptors t0 and u0"

    if target == "metal":
        msl = Path(out).read_text(encoding="utf-8", errors="replace")
        if native and any(f"[[buffer({slot})]]" not in msl for slot in (0, 1)):
            return f"{target}:{out_stem}.{ext}", "missing Metal command or output buffer"
        # Reject invalid bare unbounded array parameters in Metal entry signatures
        # (bindless resources must ride the Argument Buffer ParameterBlock).
        for line in msl.splitlines():
            if any(tok in line for tok in ("[[vertex]]", "[[fragment]]", "[[kernel]]")) and "[]" in line:
                return f"{target}:{out_stem}.{ext}", f"invalid bare unbounded array in Metal entry: {line.strip()}"

    return f"{target}:{out_stem}.{ext}", None


NATIVE_TARGETS = {"linux": "spirv", "windows": "dxil", "win32": "dxil", "darwin": "metal"}
TARGET_ARGS = {
    "spirv": ["-profile", "spirv_1_6", "-Wno-41012"],
    "dxil": ["-profile", "sm_6_6", "-DOPTICS_GFX_TARGET_DXIL=1"],
    "metal": ["-DOPTICS_GFX_TARGET_METAL=1"],
}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    selection = parser.add_mutually_exclusive_group()
    selection.add_argument("--system", default=sys.platform, help="Meson host system")
    selection.add_argument("--target", choices=[*TARGET_ARGS, "all"], help="override native selection")
    # Compatibility with the previous strict cross-platform invocation.
    selection.add_argument("--require-dxil", dest="target", action="store_const", const="all", help=argparse.SUPPRESS)
    args = parser.parse_args()
    target = args.target or NATIVE_TARGETS.get(args.system)
    if target is None:
        print(f"No native shader target for {args.system}")
        return 77

    targets = list(TARGET_ARGS) if target == "all" else [target]
    slangc = shutil.which("slangc")
    if not slangc:
        parser.error("slangc not found on PATH")
    spirv_val = shutil.which("spirv-val") if "spirv" in targets else None
    if "spirv" in targets and not spirv_val:
        parser.error("spirv-val is required for SPIR-V validation")

    # Slang invokes its DXIL backend directly. A standalone dxc executable
    # on PATH neither selects the target nor proves the backend is usable.
    shaders = parse_shaders()
    errors: list[str] = []
    with tempfile.TemporaryDirectory(prefix="optics_shader_gate_") as td:
        jobs = [(tgt, TARGET_ARGS[tgt], entry) for tgt in targets for entry in shaders]
        jobs.extend(
            (tgt, TARGET_ARGS[tgt], ("native", "composite", "comp", "composite", []))
            for tgt in targets if tgt in ("dxil", "metal")
        )
        with concurrent.futures.ThreadPoolExecutor(max_workers=min(8, os.cpu_count() or 4)) as ex:
            futs = [ex.submit(compile_one, slangc, spirv_val, td, tgt, extra, entry) for tgt, extra, entry in jobs]
            for fut in concurrent.futures.as_completed(futs):
                label, err = fut.result()
                if err:
                    errors.append(f"{label}: {err}")

    if errors:
        sys.stderr.write("shader gate failed:\n")
        for e in sorted(errors):
            sys.stderr.write(f"  - {e}\n")
        return 1

    print(f"shader gate ok: {len(jobs)} compilations across [{', '.join(targets)}]")
    return 0


if __name__ == "__main__":
    sys.exit(main())
