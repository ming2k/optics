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

import argparse
import json
import re
import subprocess
import sys
import tomllib
from pathlib import Path

from c_source import strip_comments
from meson_info import ROOT, Build

C_VERSION_RE = re.compile(
    r"^#define\s+([A-Z][A-Z0-9_]*)_VERSION_(MAJOR|MINOR|PATCH)\s+([0-9]+)\s*$",
    re.MULTILINE,
)


def project_version(directory: Path | None) -> str:
    if directory:
        return Build(directory).read("projectinfo")["version"]
    result = subprocess.run(
        ["meson", "introspect", "--projectinfo", "meson.build"], cwd=ROOT,
        capture_output=True, check=True, timeout=30,
    )
    return json.loads(result.stdout)["version"]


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
        for prefix, part, value in C_VERSION_RE.findall(strip_comments(text)):
            versions.setdefault(prefix, {})[part] = int(value)
    return versions


def check_pins(label: str, deps: dict, version: str) -> list[str]:
    return [
        f"{label}: {name} pins {spec['version']}, workspace is {version}"
        for name, spec in deps.items()
        if isinstance(spec, dict) and "path" in spec and "version" in spec and spec["version"] != version
    ]


def check_workspace(version: str, manifest: dict) -> list[str]:
    errors = check_pins("Cargo.toml", manifest["workspace"].get("dependencies", {}), version)
    for path in sorted((ROOT / "crates").glob("*/Cargo.toml")):
        with path.open("rb") as stream:
            crate = tomllib.load(stream)
        label = str(path.relative_to(ROOT))
        declared = crate.get("package", {}).get("version")
        if declared not in ({"workspace": True}, version):
            errors.append(f"{label}: package version {declared!r} does not match workspace {version}")
        for section in ("dependencies", "dev-dependencies", "build-dependencies"):
            errors += check_pins(label, crate.get(section, {}), version)
    # ADR-0169, ADR-0176 and ADR-0177 constrain the workspace layout.
    for retired in ("bindings/Cargo.toml", "bindings/crates", "crates/Cargo.toml",
                    "crates/optics", "crates/optics-motion"):
        if (ROOT / retired).exists():
            errors.append(f"{retired}: retired workspace path, use root Cargo.toml and crates/optics-*")
    return errors


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path)
    args = parser.parse_args()
    try:
        meson_version = project_version(args.build_dir)
        cargo_version, manifest = parse_cargo_manifest()
        errors = check_workspace(cargo_version, manifest)
    except (OSError, ValueError, KeyError, subprocess.SubprocessError) as exc:
        print(f"version lockstep: {exc}", file=sys.stderr)
        return 1

    if meson_version != cargo_version:
        errors.append(f"Cargo.toml workspace version {cargo_version} != meson.build {meson_version}")

    versions = parse_c_versions()
    required = ("MAJOR", "MINOR", "PATCH")
    for prefix, parts in sorted(versions.items()):
        missing = [part for part in required if part not in parts]
        if missing:
            errors.append(f"{prefix}_VERSION_{missing[0]} missing (incomplete version triple)")
            continue
        actual = f"{parts['MAJOR']}.{parts['MINOR']}.{parts['PATCH']}"
        if actual != meson_version:
            errors.append(f"{prefix}_VERSION_* is {actual}, meson.build is {meson_version}")

    # app uses the umbrella version and has no separate runtime accessor.
    for prefix in ("OPTICS", "OPTICS_GFX", "OPTICS_TEXT", "OPTICS_WINDOW", "OPTICS_UI"):
        if prefix not in versions:
            errors.append(f"{prefix}_VERSION_* triple missing")

    if errors:
        sys.stderr.write("version lockstep failed:\n")
        for error in errors:
            sys.stderr.write(f"  - {error}\n")
        return 1

    prefixes = ", ".join(sorted(versions))
    print(f"version lockstep ok: {meson_version} ({prefixes})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
