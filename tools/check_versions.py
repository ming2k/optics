#!/usr/bin/env python3
"""Version lockstep across every distribution surface.

The C libraries, the umbrella header, Meson's project version, and the Rust
workspace are four independent files that must name the same release. A
runtime accessor test cannot see Meson or Cargo, and a Cargo build cannot see
the C headers. This script reads all four surfaces from the tree and fails on
any disagreement.

Run standalone or through `meson test --suite lint`.
"""

from __future__ import annotations

import re
import sys
import tomllib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
MESON_VERSION_RE = re.compile(r"^\s*version\s*:\s*'([0-9]+\.[0-9]+\.[0-9]+)'", re.MULTILINE)
C_VERSION_RE = re.compile(
    r"^#define\s+([A-Z][A-Z0-9_]*)_VERSION_(MAJOR|MINOR|PATCH)\s+([0-9]+)\s*$",
    re.MULTILINE,
)

# The shader contract's ABI number is written twice: in the installed header a
# Slang translation unit includes, and in the pkg-config module Meson generates
# (Meson cannot read a header). A comment asking developers to keep them equal is
# not a gate, so it is checked here (ADR-0197).
SHADER_ABI_HEADER = ROOT / "libs" / "gfx" / "include" / "optics" / "gfx" / "shaders" / "optics_gfx_abi.h"
SHADER_ABI_PC_RE = re.compile(r"^optics_gfx_shader_abi\s*=\s*'([0-9]+)'", re.MULTILINE)
SHADER_ABI_HEADER_RE = re.compile(r"^#define\s+OPTICS_GFX_SHADER_ABI\s+([0-9]+)\s*$", re.MULTILINE)
PUSH_BUDGET_HEADER_RE = re.compile(
    r"^#define\s+OPTICS_GFX_SHADER_PUSH_CONSTANT_BYTES\s+([0-9]+)\s*$", re.MULTILINE
)
PUSH_BUDGET_CORE_RE = re.compile(
    r"^#define\s+OPTICS_GFX_PUSH_CONSTANT_BYTES\s+([0-9]+)u?\s*$", re.MULTILINE
)


def parse_meson_version() -> str:
    text = (ROOT / "meson.build").read_text(encoding="utf-8")
    match = MESON_VERSION_RE.search(text)
    if not match:
        raise ValueError("meson.build: no project version triple found")
    return match.group(1)


def parse_cargo_manifest() -> tuple[str, dict]:
    with (ROOT / "Cargo.toml").open("rb") as handle:
        manifest = tomllib.load(handle)
    version = manifest.get("workspace", {}).get("package", {}).get("version")
    if not isinstance(version, str):
        raise ValueError("Cargo.toml: missing [workspace.package].version")
    return version, manifest


def parse_c_versions() -> dict[str, dict[str, int]]:
    versions: dict[str, dict[str, int]] = {}
    headers = [ROOT / "include" / "optics" / "optics.h"]
    headers += sorted((ROOT / "libs").glob("*/include/**/*.h"))
    for header in headers:
        text = header.read_text(encoding="utf-8")
        for prefix, part, value in C_VERSION_RE.findall(text):
            versions.setdefault(prefix, {})[part] = int(value)
    return versions


def check_shader_contract(errors: list[str]) -> str | None:
    """The ABI number and push budget must agree across their three homes."""
    try:
        header_text = SHADER_ABI_HEADER.read_text(encoding="utf-8")
    except OSError as exc:
        errors.append(f"{SHADER_ABI_HEADER.relative_to(ROOT)}: {exc}")
        return None

    abi_match = SHADER_ABI_HEADER_RE.search(header_text)
    if not abi_match:
        errors.append("optics_gfx_abi.h: OPTICS_GFX_SHADER_ABI missing")
        return None
    abi = abi_match.group(1)

    try:
        gfx_meson = (ROOT / "libs" / "gfx" / "meson.build").read_text(encoding="utf-8")
    except OSError as exc:
        errors.append(f"libs/gfx/meson.build: {exc}")
        return abi
    pc_match = SHADER_ABI_PC_RE.search(gfx_meson)
    if not pc_match:
        errors.append("libs/gfx/meson.build: optics_gfx_shader_abi not declared")
    elif pc_match.group(1) != abi:
        errors.append(
            f"libs/gfx/meson.build publishes shader_abi {pc_match.group(1)}, "
            f"optics_gfx_abi.h defines {abi}"
        )

    shader_budget = PUSH_BUDGET_HEADER_RE.search(header_text)
    core_budget = PUSH_BUDGET_CORE_RE.search(
        (ROOT / "libs" / "gfx" / "include" / "optics" / "gfx" / "core.h").read_text(encoding="utf-8")
    )
    if not shader_budget:
        errors.append("optics_gfx_abi.h: OPTICS_GFX_SHADER_PUSH_CONSTANT_BYTES missing")
    elif not core_budget:
        errors.append("core.h: OPTICS_GFX_PUSH_CONSTANT_BYTES missing")
    elif shader_budget.group(1) != core_budget.group(1):
        errors.append(
            f"push-constant budget is {shader_budget.group(1)} in optics_gfx_abi.h and "
            f"{core_budget.group(1)} in core.h"
        )

    # A doc or a .pc string may carry the budget too; keep the published one honest.
    for surface in ("libs/gfx/meson.build",):
        text = (ROOT / surface).read_text(encoding="utf-8")
        for value in re.findall(r"'push_constant_bytes'\s*:\s*'([0-9]+)'", text):
            if shader_budget and value != shader_budget.group(1):
                errors.append(
                    f"{surface}: published push_constant_bytes {value}, "
                    f"contract says {shader_budget.group(1)}"
                )

    return abi


def main() -> int:
    errors: list[str] = []

    try:
        meson_version = parse_meson_version()
    except (OSError, ValueError) as exc:
        errors.append(str(exc))
        meson_version = None

    try:
        cargo_version, root_cargo_manifest = parse_cargo_manifest()
    except (OSError, ValueError, tomllib.TOMLDecodeError) as exc:
        errors.append(str(exc))
        cargo_version = None
        root_cargo_manifest = {}

    if meson_version and cargo_version and meson_version != cargo_version:
        errors.append(f"Cargo.toml workspace version {cargo_version} != meson.build {meson_version}")

    if cargo_version:
        ws_deps = root_cargo_manifest.get("workspace", {}).get("dependencies", {})
        for name, spec in ws_deps.items():
            if not isinstance(spec, dict) or "path" not in spec:
                continue
            version = spec.get("version")
            if isinstance(version, str) and version != cargo_version:
                errors.append(
                    f"Cargo.toml [workspace.dependencies]: {name} pins "
                    f"{version}, workspace is {cargo_version}"
                )

        for manifest_path in sorted((ROOT / "crates").glob("*/Cargo.toml")):
            try:
                with manifest_path.open("rb") as handle:
                    manifest = tomllib.load(handle)
            except (OSError, tomllib.TOMLDecodeError) as exc:
                errors.append(f"{manifest_path.relative_to(ROOT)}: {exc}")
                continue
            for section in ("dependencies", "dev-dependencies", "build-dependencies"):
                for name, spec in manifest.get(section, {}).items():
                    if not isinstance(spec, dict) or "path" not in spec:
                        continue
                    version = spec.get("version")
                    if isinstance(version, str) and version != cargo_version:
                        errors.append(
                            f"{manifest_path.relative_to(ROOT)}: dependency {name} pins "
                            f"{version}, workspace is {cargo_version}"
                        )

    versions = parse_c_versions()
    required = ("MAJOR", "MINOR", "PATCH")
    for prefix, parts in sorted(versions.items()):
        missing = [part for part in required if part not in parts]
        if missing:
            errors.append(f"{prefix}_VERSION_{missing[0]} missing (incomplete version triple)")
            continue
        actual = f"{parts['MAJOR']}.{parts['MINOR']}.{parts['PATCH']}"
        if meson_version and actual != meson_version:
            errors.append(f"{prefix}_VERSION_* is {actual}, meson.build is {meson_version}")

    optics = versions.get("OPTICS")
    if optics is None:
        errors.append("include/optics/optics.h: OPTICS_VERSION_* triple missing")
    elif meson_version:
        actual = f"{optics['MAJOR']}.{optics['MINOR']}.{optics['PATCH']}"
        if actual != meson_version:
            errors.append(f"OPTICS_VERSION_* is {actual}, meson.build is {meson_version}")

    if (ROOT / "bindings" / "Cargo.toml").exists():
        errors.append("bindings/Cargo.toml exists: the workspace root must be the repository root")
    if (ROOT / "bindings" / "crates").exists():
        errors.append("bindings/crates exists: Rust crates must live under repository-root crates/")
    if (ROOT / "crates" / "Cargo.toml").exists():
        errors.append("crates/Cargo.toml exists: the workspace root must be the repository root")
    if (ROOT / "crates" / "optics").exists():
        errors.append(
            "crates/optics exists: the Rust facade crate is retired (ADR-0176); "
            "depend on optics-* crates directly"
        )
    if (ROOT / "crates" / "optics-motion").exists():
        errors.append(
            "crates/optics-motion exists: motion was absorbed into optics-ui::motion (ADR-0177)"
        )

    shader_abi = check_shader_contract(errors)

    if errors:
        sys.stderr.write("version lockstep failed:\n")
        for error in errors:
            sys.stderr.write(f"  - {error}\n")
        return 1

    prefixes = ", ".join(sorted(versions))
    print(f"version lockstep ok: {meson_version} ({prefixes}; shader abi {shader_abi})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
