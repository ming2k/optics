#!/usr/bin/env python3
"""Check public resource coverage, test registration and attribution (ADR-0130)."""

import argparse
import json
import re
import subprocess
import sys
import tomllib
from functools import cache
from pathlib import Path

from c_source import function_spans, strip_comments
from meson_info import ROOT, Build

CONFIG = ROOT / "tools/config"
CREATE_RE = re.compile(r"\b(optics_(?:gfx|text|ui|window|app)_(?:[a-z0-9_]+_)?create)\s*\(")
CALL_RE = re.compile(r"\b([A-Za-z_]\w*)\s*\(")
RELEASE_SUFFIXES = ("_release", "_destroy", "_free")


def read_config(path: Path, role: str) -> dict[str, dict[str, str]]:
    with path.open("rb") as stream:
        try:
            data = tomllib.load(stream)
        except tomllib.TOMLDecodeError as exc:
            raise ValueError(f"{path}: {exc}") from exc
    rows = data.get("kind", {})
    if data.keys() - {"kind"} or not isinstance(rows, dict):
        raise ValueError(f"{path}: expected [kind.<constructor>] tables")
    required = {"lane"} if role == "lane" else {"reason", "replaces"}
    optional = {"requires"} if role == "lane" else {"no_release_twin"}
    for name, row in rows.items():
        if (not isinstance(row, dict) or not required <= row.keys() <= required | optional
                or any(not isinstance(v, str) or not v.strip() for v in row.values())):
            raise ValueError(f"{path}: invalid {role} fields for {name}, expected "
                             f"{sorted(required)} and optional {sorted(optional)} as nonempty strings")
        if row.get("requires") not in (None, "vulkan", "text"):
            raise ValueError(f"{path}: unknown build requirement for {name}")
    return rows


def registered_sources(tests: list[dict], targets: list[dict]) -> set[Path]:
    """Only the executable launched by test() counts, never an argument or dependency."""
    commands = {Path(test["cmd"][0]).resolve() for test in tests}
    return {
        Path(source).resolve()
        for target in targets if target["type"] == "executable"
        if any(Path(output).resolve() in commands for output in target["filename"])
        for group in target["target_sources"] for source in group.get("sources", [])
    }


def functions(code: str) -> dict[str, set[str]]:
    return {name: set(CALL_RE.findall(code[a:b])) for name, a, b in function_spans(code)}


@cache
def source_calls(path: Path) -> dict[str, set[str]]:
    return functions(strip_comments(path.read_text(encoding="utf-8")))


def reachable(bodies: dict[str, set[str]], symbol: str) -> set[str]:
    """Follow direct calls to same-file helpers, including cycles."""
    pending = [symbol]
    seen = set()
    while pending:
        name = pending.pop()
        if name not in seen:
            seen.add(name)
            pending.extend(bodies.get(name, ()))
    return seen


def missing_calls(bodies: dict[str, set[str]], symbol: str, *required: str) -> list[str]:
    calls = reachable(bodies, symbol)
    return [name for name in required if name not in calls]


def check_lane(entry: str, kind: str, twin: str, registered: set[Path] | None) -> list[str]:
    filename, _, symbol = entry.partition("::")
    path = (ROOT / filename).resolve()
    if not path.is_relative_to(ROOT / "tests") or not path.is_file():
        return [f"{entry}: expected an existing source under tests/"]
    errors = []
    if registered is not None and path not in registered:
        errors.append(f"{entry}: no registered Meson test launches an executable built from {filename}")
    bodies = source_calls(path)
    if symbol not in bodies or symbol not in reachable(bodies, "main"):
        errors.append(f"{entry}: expected a function reachable from main in this file")
    else:
        for call in missing_calls(bodies, symbol, kind, twin):
            errors.append(f"{entry}: missing call to {call}() in lane or same-file helpers")
    return errors


def check_coverage(kinds: set[str], declarations: set[str], lanes: dict, exemptions: dict,
                   registered: set[Path], features: dict[str, bool]) -> list[str]:
    errors = []
    for name in sorted((lanes.keys() | exemptions.keys()) - kinds):
        errors.append(f"{name}: stale configuration, no public constructor")
    for name in sorted(kinds):
        if (name in lanes) == (name in exemptions):
            errors.append(f"{name}: expected exactly one lane or exemption")
            continue
        stem = name.removesuffix("_create")
        twin = next((stem + s for s in RELEASE_SUFFIXES if stem + s in declarations), None)
        if name in exemptions:
            row = exemptions[name]
            replacement = (ROOT / row["replaces"]).resolve()
            if not replacement.is_relative_to(ROOT) or not replacement.is_file():
                errors.append(f"{name}: invalid replacement {row['replaces']}")
            if (twin is None) != ("no_release_twin" in row):
                errors.append(f"{name}: no_release_twin must match absence of a release function")
        elif twin is None:
            errors.append(f"{name}: no public release function")
        else:
            row = lanes[name]
            enabled = "requires" not in row or features[row["requires"]]
            errors += check_lane(row["lane"], name, twin, registered if enabled else None)
    return errors


def check_capabilities(build: Build) -> list[str]:
    enabled = build.options["observe_attribution"]
    # Use the active compile commands. Version bumps leave stale objects on disk.
    commands = json.loads((build.directory / "compile_commands.json").read_bytes())
    source = ROOT / "libs/gfx/src/core/observe.c"
    objects = {
        Path(cmd["directory"]) / cmd["output"] for cmd in commands
        if (Path(cmd["directory"]) / cmd["file"]).resolve() == source
    }
    if not objects:
        return [f"compile {build.directory} before checking observe.c"]
    errors = []
    for path in sorted(objects):
        result = subprocess.run(["nm", str(path)], capture_output=True, text=True, timeout=30)
        if result.returncode or not result.stdout.strip():
            errors.append(f"nm failed for {path}: {result.stderr.strip()}")
        elif bool(re.search(r"\b[tT] _?name_render(?:\.|$)", result.stdout, re.MULTILINE)) != enabled:
            errors.append(f"{path}: name_render presence disagrees with observe_attribution={enabled}")
    return errors


def check(build: Build) -> list[str]:
    kinds = set()
    declarations = set()
    for header in (ROOT / "libs").glob("*/include/**/*.h"):
        code = strip_comments(header.read_text(encoding="utf-8"))
        kinds.update(CREATE_RE.findall(code))
        declarations.update(CALL_RE.findall(code))
    if not kinds:
        return ["no public constructors found"]
    lanes = read_config(CONFIG / "leak-lanes.toml", "lane")
    exemptions = read_config(CONFIG / "leak-exempt.toml", "exemption")
    registered = registered_sources(build.read("tests"), build.read("targets"))
    features = {"vulkan": build.vulkan, "text": build.text}
    errors = check_coverage(kinds, declarations, lanes, exemptions, registered, features)
    errors += check_capabilities(build)
    if not errors:
        active = sum("requires" not in row or features[row["requires"]] for row in lanes.values())
        print(f"Leak coverage: {len(kinds)} constructors, {len(exemptions)} exemptions, "
              f"{active}/{len(lanes)} lanes enabled and registered in this build")
    return errors


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", required=True, type=Path)
    args = parser.parse_args()
    try:
        errors = check(Build(args.build_dir))
    except (OSError, ValueError, KeyError, subprocess.TimeoutExpired) as exc:
        errors = [str(exc)]
    for error in errors:
        print(f"leak coverage: {error}", file=sys.stderr)
    return int(bool(errors))


if __name__ == "__main__":
    sys.exit(main())
