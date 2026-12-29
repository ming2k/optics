"""Check the Cargo workspace against the version supplied by Meson."""

import sys
import tomllib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def check_pins(label: str, deps: dict, version: str) -> list[str]:
    return [
        f"{label}: {name} pins {spec['version']}, expected {version}"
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
                    "crates/optics", "crates/optics-motion", "crates/optics-material",
                    "crates/optics-svg", "crates/optics-scene"):
        if (ROOT / retired).exists():
            errors.append(f"{retired}: retired workspace path, use root Cargo.toml and crates/optics-*")
    return errors


if __name__ == "__main__":
    version, = sys.argv[1:]
    with (ROOT / "Cargo.toml").open("rb") as stream:
        manifest = tomllib.load(stream)
    actual = manifest["workspace"]["package"]["version"]
    errors = check_workspace(version, manifest)
    if actual != version:
        errors.append(f"Cargo.toml: workspace version {actual} differs from Meson {version}")
    if errors:
        sys.exit("\n".join(errors))
