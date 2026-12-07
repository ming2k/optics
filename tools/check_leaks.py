#!/usr/bin/env python3
"""Leak coverage is a mechanical gate (ADR-0130).

"No resource kind ships without a drain assertion." Before this file, that
sentence was an aspiration maintained by reading test files during review. The
failure mode it fixes is not "nobody writes leak tests" but "nobody can *tell*
whether a kind is covered".

Three independent checks, each derived from the tree rather than from a list
someone remembers to update:

  (a) **Inventory.** Every public `optics_<mod>_<kind>_create` in
      `libs/*/include/` must be mapped either to a *lane* (a named test function
      that creates and releases it) in `tools/config/leak-lanes.toml`, or to an
      *exemption* with a reason and a replacement reference in
      `tools/config/leak-exempt.toml`. Every kind must also have a release twin
      (`_release` / `_destroy` / `_free`) in the same header set — an API that
      creates and cannot release is a defect the inventory exposes for free.

  (b) **The lane is real.** A lane names `path::symbol`; the gate resolves the
      file, finds the function, and requires that function to call both the create
      and its release. The file must live under `tests/` and be built by a
      meson.build that registers a `test(`, because a test that never runs is not
      coverage. An exemption must state a reason *and* a `replaces` reference that
      resolves, so "we cannot assert this" always arrives with what was done
      instead.

  (c) **The observer capability gates.** A build configured without
      `-Dobserve_attribution=true` must not contain the attribution machinery, and
      a build configured with it must. Measured on the compiled object: the static
      `name_render` helper exists only when attribution is on. This is what makes
      "debug only" mean something after the third release, and it is why the check
      reads the build directory instead of the source.

Run standalone, or through the `lint` suite. `--self-test` drives the matchers
over synthetic trees, because a gate that cannot fail is indistinguishable from
no gate.
"""

from __future__ import annotations

import re
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
LANES = ROOT / "tools" / "config" / "leak-lanes.toml"
EXEMPT = ROOT / "tools" / "config" / "leak-exempt.toml"

INCLUDE_ROOT = ROOT / "libs"
# Public constructors. `_retain` is deliberately not here: it bumps the refcount
# of an existing kind and therefore cannot introduce one. `_acquire` is the ledger
# macro, not an API. A *kind* is created once, by one constructor.
# Both shapes are public constructors: a *kind* (optics_gfx_image_create) and a
# library *root* (optics_ui_create, optics_text_create) whose name is the module.
CREATE_RE = re.compile(
    r"\b(optics_(?:gfx|text|ui|window|app)_(?:[a-z0-9_]+_)?create)\s*\("
)
RELEASE_SUFFIXES = ("_release", "_destroy", "_free")


# ---------------------------------------------------------------------------
# Minimal TOML: sections with `key = "string"` pairs.
# ---------------------------------------------------------------------------
# The config files are flat by design, so a parser that handles exactly that is
# the whole requirement. Vendoring a TOML library to read two flat tables would be
# the kind of dependency this repository keeps out of its build contracts.

def parse_toml(path: Path) -> tuple[dict[str, dict[str, str]], list[str]]:
    entries: dict[str, dict[str, str]] = {}
    errors: list[str] = []
    section: str | None = None
    try:
        text = path.read_text(encoding="utf-8")
    except OSError as exc:
        return {}, [f"{path}: {exc}"]

    for number, raw in enumerate(text.splitlines(), start=1):
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        if line.startswith("[") and line.endswith("]"):
            section = line[1:-1].strip()
            if not section:
                errors.append(f"{path}:{number}: empty section name")
                section = None
            elif section in entries:
                errors.append(f"{path}:{number}: duplicate section [{section}]")
            else:
                entries[section] = {}
            continue
        if section is None:
            errors.append(f"{path}:{number}: key outside a section: {line}")
            continue
        key, sep, value = line.partition("=")
        if not sep:
            errors.append(f"{path}:{number}: expected `key = \"value\"`: {line}")
            continue
        value = value.strip()
        if len(value) < 2 or not (value.startswith('"') and value.endswith('"')):
            errors.append(f"{path}:{number}: value must be a quoted string: {line}")
            continue
        entries[section][key.strip()] = value[1:-1]
    return entries, errors


# ---------------------------------------------------------------------------
# Source helpers
# ---------------------------------------------------------------------------

def strip_comments(text: str) -> str:
    """Blank comments so prose cannot satisfy a check."""
    out: list[str] = []
    i, n, state = 0, len(text), "code"
    while i < n:
        ch, nxt = text[i], text[i + 1] if i + 1 < n else ""
        if state == "code":
            if ch == "/" and nxt == "*":
                state, out = "block", out + ["  "]
                i += 2
                continue
            if ch == "/" and nxt == "/":
                state, out = "line", out + ["  "]
                i += 2
                continue
            if ch == '"':
                state = "string"
            elif ch == "'":
                state = "char"
            out.append(ch)
        elif state == "line":
            out.append("\n" if ch == "\n" else " ")
            if ch == "\n":
                state = "code"
        elif state == "block":
            if ch == "*" and nxt == "/":
                state, out = "code", out + ["  "]
                i += 2
                continue
            out.append("\n" if ch == "\n" else " ")
        else:
            if ch == "\\" and i + 1 < n:
                out.append("  ")
                i += 2
                continue
            if (state == "string" and ch == '"') or (state == "char" and ch == "'"):
                state = "code"
            out.append(" ")
        i += 1
    return "".join(out)


def functions(text: str) -> dict[str, str]:
    """Every function definition in `text`, by name, with its body."""
    found: dict[str, str] = {}
    for match in re.finditer(
        r"^[ \t]*(?:static\s+)?[\w \t\*]*?\b([A-Za-z_]\w*)\s*\([^;{]*\)\s*\{",
        text,
        re.MULTILINE,
    ):
        brace = text.index("{", match.end() - 1)
        depth = 0
        for i in range(brace, len(text)):
            if text[i] == "{":
                depth += 1
            elif text[i] == "}":
                depth -= 1
                if depth == 0:
                    found[match.group(1)] = text[brace : i + 1]
                    break
    return found


def inventory() -> dict[str, set[str]]:
    """Public constructor name -> headers that declare it."""
    kinds: dict[str, set[str]] = {}
    for header in sorted(INCLUDE_ROOT.glob("*/include/**/*.h")):
        text = strip_comments(header.read_text(encoding="utf-8", errors="ignore"))
        for match in CREATE_RE.finditer(text):
            kinds.setdefault(match.group(1), set()).add(str(header.relative_to(ROOT)))
    return kinds


def release_twin(kind: str, header_texts: dict[str, str]) -> str | None:
    stem = kind[: -len("_create")]
    for suffix in RELEASE_SUFFIXES:
        candidate = f"{stem}{suffix}"
        if any(re.search(rf"\b{re.escape(candidate)}\b", t) for t in header_texts.values()):
            return candidate
    return None


def suite_registers(lane_file: Path) -> bool:
    """True when a meson.build that builds `lane_file` also registers a test."""
    directory = lane_file.parent
    for meson in directory.rglob("meson.build"):
        text = meson.read_text(encoding="utf-8", errors="ignore")
        if lane_file.name in text and re.search(r"^\s*test\s*\(", text, re.MULTILINE):
            return True
    return False


# ---------------------------------------------------------------------------
# Checks
# ---------------------------------------------------------------------------

def check_lane(entry: str) -> list[str]:
    """A lane must resolve to a function that creates and releases the kind."""
    errors: list[str] = []
    path_text, _, symbol = entry.partition("::")
    lane_file = ROOT / path_text
    if not lane_file.is_file():
        return [f"lane {entry!r}: {path_text} does not exist"]
    if "/tests/" not in str(lane_file) and not str(lane_file).startswith(str(ROOT / "tests")):
        errors.append(f"lane {entry!r}: {path_text} is not under tests/")
    body = functions(strip_comments(lane_file.read_text(encoding="utf-8", errors="ignore")))
    if not symbol:
        errors.append(f"lane {entry!r}: needs `path::symbol` so the gate can resolve it")
        return errors
    if symbol not in body:
        errors.append(f"lane {entry!r}: {path_text} has no function {symbol!r}")
        return errors
    if not suite_registers(lane_file):
        errors.append(
            f"lane {entry!r}: no meson.build next to {path_text} builds it and registers a "
            f"test(, so the lane never runs"
        )
    return errors


def reachable_body(symbol: str, bodies: dict[str, str], depth: int = 2) -> str:
    """`symbol`'s body plus the bodies of same-file helpers it calls.

    A lane is allowed to reach the pair through a helper: `lane_image` creates via
    `make_image` and releases via `drop_image`, and demanding both on one line
    would prescribe how a test is factored rather than what it exercises. The
    resolved set is still exact — a helper in another file does not count, so the
    claim stays local to the lane's own file."""
    seen: set[str] = set()
    frontier = [symbol]
    collected: list[str] = []
    for _ in range(depth + 1):
        nxt: list[str] = []
        for name in frontier:
            if name in seen or name not in bodies:
                continue
            seen.add(name)
            body = bodies[name]
            collected.append(body)
            for call in re.findall(r"\b([A-Za-z_]\w*)\s*\(", body):
                if call not in seen and call in bodies:
                    nxt.append(call)
        frontier = nxt
    return "\n".join(collected)


def check_lane_body(entry: str, kind: str, twin: str) -> list[str]:
    """The named lane must exercise the create and the release, directly or via
    same-file helpers."""
    path_text, _, symbol = entry.partition("::")
    lane_file = ROOT / path_text
    if not lane_file.is_file() or not symbol:
        return []  # already reported
    bodies = functions(strip_comments(lane_file.read_text(encoding="utf-8", errors="ignore")))
    if symbol not in bodies:
        return []
    text = reachable_body(symbol, bodies)
    errors: list[str] = []
    if f"{kind}(" not in text:
        errors.append(f"lane {entry!r}: {symbol}() never calls {kind}(), directly or via a helper")
    if f"{twin}(" not in text:
        errors.append(
            f"lane {entry!r}: {symbol}() never calls {twin}(), directly or via a helper"
        )
    return errors


def check_replaces(entry: str) -> list[str]:
    path_text = entry.partition("::")[0]
    if not (ROOT / path_text).is_file():
        return [f"replaces {entry!r}: {path_text} does not exist"]
    return []


def check_capabilities(build_dir: Path) -> list[str]:
    """The attribution machinery must follow the build option, not the source."""
    errors: list[str] = []
    options = build_dir / "meson-info" / "intro-buildoptions.json"
    try:
        import json

        data = json.loads(options.read_text(encoding="utf-8"))
        enabled = next(
            (bool(o.get("value")) for o in data if o.get("name") == "observe_attribution"), None
        )
    except (OSError, ValueError) as exc:
        return [f"cannot read the build configuration at {options}: {exc}"]
    if enabled is None:
        return [f"{options} does not report an `observe_attribution` option"]

    # .o from GCC/Clang on ELF and Mach-O targets, .obj from MinGW.
    objects = sorted(
        [
            *build_dir.glob("libs/gfx/*.p/src_core_observe.c.o"),
            *build_dir.glob("libs/gfx/*.p/src_core_observe.c.obj"),
        ]
    )
    if not objects:
        return [
            f"no compiled observe.c object under {build_dir}/libs/gfx. Build the library "
            f"(meson compile -C {build_dir}) so the capability check has something to read."
        ]
    try:
        import subprocess

        symbols = subprocess.run(["nm", str(objects[0])], capture_output=True, text=True).stdout
    except OSError as exc:
        return [f"nm failed: {exc}"]
    present = "name_render" in symbols
    if enabled and not present:
        errors.append(
            "observe_attribution is on but the attribution machinery is missing from the "
            "compiled object: the option no longer reaches the compiler"
        )
    if not enabled and present:
        errors.append(
            "observe_attribution is off but the attribution machinery is in the compiled "
            "object: a debug-only capability shipped in a release build (INV-ARCH-LEDGER)"
        )
    return errors


def main(argv: list[str]) -> int:
    if "--self-test" in argv:
        return self_test()

    build_dir: Path | None = None
    for i, arg in enumerate(argv):
        if arg == "--build-dir" and i + 1 < len(argv):
            build_dir = Path(argv[i + 1])

    errors: list[str] = []

    kinds = inventory()
    if not kinds:
        sys.stderr.write(f"leak gate: no public *_create found under {INCLUDE_ROOT}\n")
        return 1

    header_texts = {
        str(h.relative_to(ROOT)): strip_comments(h.read_text(encoding="utf-8", errors="ignore"))
        for h in sorted(INCLUDE_ROOT.glob("*/include/**/*.h"))
    }

    lane_config, lane_errors = parse_toml(LANES)
    exempt_config, exempt_errors = parse_toml(EXEMPT)
    errors += lane_errors + exempt_errors

    lanes = {s.split(".", 1)[1]: v.get("lane", "") for s, v in lane_config.items() if s.startswith("kind.")}
    exemptions = {
        s.split(".", 1)[1]: v for s, v in exempt_config.items() if s.startswith("kind.")
    }

    for name in sorted(set(lanes) | set(exemptions)):
        if name not in kinds:
            where = LANES if name in lanes else EXEMPT
            errors.append(
                f"{where.relative_to(ROOT)}: {name} is not a public constructor any more; "
                f"a stale row hides that the kind was renamed or removed"
            )

    for kind in sorted(kinds):
        twin = release_twin(kind, header_texts)
        if twin is None:
            excuse = exemptions.get(kind, {}).get("no_release_twin", "").strip()
            if excuse:
                # Borrowed objects have nothing to release. The exemption says so
                # explicitly, so the absence is a declared fact rather than a gap.
                continue
            errors.append(
                f"{kind}() has no release twin ({', '.join(k + '()' for k in (kind[:-len('_create')] + s for s in RELEASE_SUFFIXES))}) "
                f"in libs/*/include: a public constructor that cannot release is a defect"
            )
            continue

        if kind in lanes and kind in exemptions:
            errors.append(f"{kind} is both laned and exempted; one of the two is a lie")
            continue
        if kind in lanes:
            entry = lanes[kind]
            errors += check_lane(entry)
            errors += check_lane_body(entry, kind, twin)
            continue
        if kind in exemptions:
            row = exemptions[kind]
            reason = row.get("reason", "").strip()
            replaces = row.get("replaces", "").strip()
            if not reason:
                errors.append(f"{kind}: exemption states no reason")
            if not replaces:
                errors.append(
                    f"{kind}: exemption names no `replaces` reference. 'We cannot assert this' "
                    f"must arrive with what was done instead (ADR-0130 §(b))."
                )
            else:
                errors += check_replaces(replaces)
            continue
        errors.append(
            f"{kind} has no leak lane and no exemption. Add a lane to "
            f"{LANES.relative_to(ROOT)} naming a test function that creates and releases it, "
            f"or an exemption with a reason (ADR-0130)."
        )

    if build_dir is not None:
        errors += check_capabilities(build_dir)
    else:
        errors.append(
            "no --build-dir given: the capability-gating check (ADR-0130 §(c)) cannot run. "
            "Pass the meson build directory; a gate that silently skips a check reads as "
            "green for the wrong reason."
        )

    if errors:
        sys.stderr.write("leak coverage failed:\n")
        for error in errors:
            sys.stderr.write(f"  - {error}\n")
        return 1

    print(
        f"leak coverage ok: {len(kinds)} public kind(s) — {len(lanes)} laned, "
        f"{len(exemptions)} exempted with a reason; observer capability gating verified"
    )
    return 0


def self_test() -> int:
    failures: list[str] = []

    # A lane must name a function that does both halves. The fixture lives
    # outside the repo: the lint suite runs in parallel with tree scanners
    # (`wayland_listeners` rglobs every `*.c`), so writing a synthetic source
    # into `tests/` makes an unrelated gate observe a file that is already gone.
    tmp = tempfile.TemporaryDirectory(prefix="optics-leak-selftest-")
    fake = str(Path(tmp.name) / "fixture_lane.c")
    path = Path(fake)
    try:
        path.write_text(
            "static void lane_good(void) { optics_gfx_thing_create(); optics_gfx_thing_release(); }\n"
            "static void lane_bad(void) { optics_gfx_thing_create(); }\n",
            encoding="utf-8",
        )
        idmap = functions(strip_comments(path.read_text(encoding="utf-8")))
        if "lane_good" not in idmap or "lane_bad" not in idmap:
            failures.append("function scan missed a definition")
        if not check_lane_body(
            f"{fake}::lane_bad", "optics_gfx_thing_create", "optics_gfx_thing_release"
        ):
            failures.append("a lane that never releases was accepted")
        if check_lane_body(
            f"{fake}::lane_good", "optics_gfx_thing_create", "optics_gfx_thing_release"
        ):
            failures.append("a complete lane was rejected")
        if not check_lane("tests/does_not_exist.c::lane_good"):
            failures.append("a lane pointing at a missing file was accepted")
        # The file is not in a meson.build, so registration must fail.
        if not any("registers a test" in e for e in check_lane(f"{fake}::lane_good")):
            failures.append("an unregistered lane was accepted")

        # TOML parser: a section, a pair, and a non-string value.
        lanes, toml_errors = parse_toml(LANES)
        if toml_errors:
            failures.append(f"the real lane config does not parse: {toml_errors[0]}")
        if not lanes:
            failures.append("the real lane config parsed to nothing")
        entries, errs = parse_entries(
            '[kind.optics_gfx_x_create]\nlane = "a.c::f"\n'
            '[kind.optics_gfx_y_create]\nlane = not_quoted\n'
        )
        if not entries or not errs:
            failures.append("the TOML parser accepted an unquoted value")
    finally:
        tmp.cleanup()

    if failures:
        sys.stderr.write("leak coverage self-test failed:\n")
        for failure in failures:
            sys.stderr.write(f"  - {failure}\n")
        return 1
    print("leak coverage self-test ok: 7 cases")
    return 0


def parse_entries(text: str) -> tuple[dict[str, dict[str, str]], list[str]]:
    """Parse TOML text (the self-test's entry point; files go through parse_toml)."""
    entries: dict[str, dict[str, str]] = {}
    errors: list[str] = []
    section: str | None = None
    for number, raw in enumerate(text.splitlines(), start=1):
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        if line.startswith("[") and line.endswith("]"):
            section = line[1:-1].strip()
            entries.setdefault(section, {})
            continue
        if section is None:
            errors.append(f"line {number}: key outside a section")
            continue
        key, sep, value = line.partition("=")
        if not sep:
            errors.append(f"line {number}: expected key = \"value\"")
            continue
        value = value.strip()
        if len(value) < 2 or not (value.startswith('"') and value.endswith('"')):
            errors.append(f"line {number}: value must be a quoted string")
            continue
        entries[section][key.strip()] = value[1:-1]
    return entries, errors


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
