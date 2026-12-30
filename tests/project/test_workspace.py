"""Check the Cargo workspace against the root version."""

import sys
import tomllib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def check_pins(label: str, deps: dict, version: str) -> list[str]:
    return [
        f"{label}: {name} pins {spec['version']}, expected {version}"
        for name, spec in deps.items()
        if isinstance(spec, dict) and "path" in spec and "version" in spec and spec["version"] not in {version, "=" + version}
    ]


def check_workspace(version: str, manifest: dict) -> list[str]:
    workspace = manifest["workspace"]
    shared = workspace.get("dependencies", {})
    errors = check_pins("Cargo.toml", shared, version)
    members = {path for pattern in workspace["members"] for path in ROOT.glob(pattern)}
    for mod in ("gfx", "text"):
        for suffix in ("", "-sys"):
            path = ROOT / "crates" / f"optics-{mod}{suffix}"
            if not (path / "Cargo.toml").is_file():
                errors.append(f"{path.relative_to(ROOT)}: missing Rust binding")
    for path in sorted(ROOT.glob("crates/*/Cargo.toml")):
        with path.open("rb") as stream:
            crate = tomllib.load(stream)
        label = str(path.relative_to(ROOT))
        if path.parent not in members:
            errors.append(f"{label}: not in Cargo workspace")
        name = crate["package"]["name"]
        if not name.startswith("optics-") or name != path.parent.name:
            errors.append(f"{label}: expected optics package matching directory, got {name}")
        declared = crate.get("package", {}).get("version")
        if declared not in ({"workspace": True}, version):
            errors.append(f"{label}: package version {declared!r} does not match workspace {version}")
        for table in [crate, *crate.get("target", {}).values()]:
            for section in ("dependencies", "dev-dependencies", "build-dependencies"):
                deps = table.get(section, {})
                errors += check_pins(label, deps, version)
                for dep, spec in deps.items():
                    if isinstance(spec, dict) and spec.get("workspace"):
                        spec = shared[dep]
                    package = spec.get("package", dep) if isinstance(spec, dict) else dep
                    if package.startswith("portico-"):
                        errors.append(f"{label}: Optics cannot depend on {package}")
    # ADR-0169, ADR-0176 and ADR-0177 constrain the workspace layout.
    for retired in ("bindings/Cargo.toml", "bindings/crates", "crates/Cargo.toml",
                    "crates/optics", "crates/optics-motion", "crates/optics-material",
                    "crates/optics-svg", "crates/optics-scene",
                    "crates/optics-ui", "crates/optics-ui-sys", "crates/optics-app",
                    "crates/optics-app-sys", "crates/optics-window", "crates/optics-window-sys"):
        if (ROOT / retired).exists():
            errors.append(f"{retired}: retired workspace path")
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
