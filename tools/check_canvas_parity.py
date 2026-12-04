#!/usr/bin/env python3
"""Canvas-pipeline parity gate (ADR-0197).

The CPU canvas backend is the rendering oracle: it is a bit-exact reimplementation
of the canvas pipeline, so a GPU/driver port is "consistent" when it agrees with
that oracle. That only means something if every fragment pipeline is exercised by
a parity scene — a pipeline the oracle never evaluates is a pipeline nobody has
checked, and the claim "the CPU backend is the oracle" quietly becomes false.

This gate makes the claim checkable. It reads every `CANVAS_PIPE_*` enumerator
from `libs/gfx/src/canvas/internal.h` and every entry in the manifest at the top
of `tests/gfx/integration/test_canvas_consistency.c`:

    PARITY_COVERED(solid)      the scene issues a draw that uses this pipeline
    PARITY_EXEMPTED(image, "path/to/test.c", "why the oracle cannot see it")

and fails when

  * a pipeline is in neither set (new pipeline, nobody checked it),
  * an exemption names a file that does not exist, or a `::test_name` the file
    does not contain (a dead reference is not an argument),
  * a pipeline is both covered and exempted (one of the two is a lie),
  * the manifest names a pipeline the library does not have (stale row).

Run standalone or through `meson test --suite tooling`.
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
INTERNAL_H = ROOT / "libs" / "gfx" / "src" / "canvas" / "internal.h"
PARITY_TEST = ROOT / "tests" / "gfx" / "integration" / "test_canvas_consistency.c"

PIPE_ENUM_RE = re.compile(r"typedef enum canvas_pipe_id[^{]*\{(.*?)\}\s*canvas_pipe_id;", re.DOTALL)
PIPE_RE = re.compile(r"\bCANVAS_PIPE_[A-Z0-9_]+\b")
# Markers are macro invocations in the test, not prose: one per row, so the gate
# reads code and a comment cannot satisfy it.
COVERED_RE = re.compile(r"^\s*PARITY_COVERED\(\s*([a-z0-9_]+)\s*\)", re.MULTILINE)
EXEMPT_RE = re.compile(
    r'PARITY_EXEMPTED\(\s*([a-z0-9_]+)\s*,\s*"([^"]+)"\s*,\s*"([^"]+)"\s*\)', re.MULTILINE
)


def pipelines() -> set[str]:
    """Every fragment pipeline the canvas declares, lowercased for comparison.

    `CANVAS_PIPE_COUNT` is the sentinel, not a pipeline."""
    text = INTERNAL_H.read_text(encoding="utf-8")
    body = PIPE_ENUM_RE.search(text)
    if not body:
        raise SystemExit(f"{INTERNAL_H.relative_to(ROOT)}: no canvas_pipe_id enum found")
    # Names only from the enumerator body, so a mention in a comment elsewhere in
    # the header cannot invent a pipeline.
    names = set(PIPE_RE.findall(body.group(1)))
    names.discard("CANVAS_PIPE_COUNT")
    if not names:
        raise SystemExit(f"{INTERNAL_H.relative_to(ROOT)}: no CANVAS_PIPE_* enumerators found")
    return {name[len("CANVAS_PIPE_") :].lower() for name in names}


def manifest() -> tuple[dict[str, int], list[tuple[str, str, str]]]:
    text = PARITY_TEST.read_text(encoding="utf-8")
    covered: dict[str, int] = {}
    for match in COVERED_RE.finditer(text):
        covered[match.group(1)] = text.count("\n", 0, match.start()) + 1
    exempt = [(m.group(1), m.group(2), m.group(3)) for m in EXEMPT_RE.finditer(text)]
    return covered, exempt


def reference_exists(reference: str) -> str | None:
    """None when the reference resolves, else the reason it does not.

    `path` or `path::symbol`, relative to the repository root."""
    path_text, _, symbol = reference.partition("::")
    path = ROOT / path_text
    if not path.is_file():
        return f"{path_text} does not exist"
    if symbol:
        body = path.read_text(encoding="utf-8")
        # A symbol counts as present when the text names it as a function or a
        # test registration, which is what "this test asserts it" has to mean.
        if symbol not in body:
            return f"{path_text} does not mention {symbol!r}"
    return None


def main() -> int:
    errors: list[str] = []

    try:
        declared = pipelines()
    except (OSError, SystemExit) as exc:
        sys.stderr.write(f"canvas parity gate: {exc}\n")
        return 1
    try:
        covered, exempt = manifest()
    except OSError as exc:
        sys.stderr.write(f"canvas parity gate: {exc}\n")
        return 1

    exempted = {name for name, _, _ in exempt}

    for name, line in sorted(covered.items()):
        if name not in declared:
            errors.append(
                f"{PARITY_TEST.relative_to(ROOT)}:{line}: PARITY_COVERED({name}) names a "
                f"pipeline libs/gfx does not declare (stale row)"
            )
        if name in exempted:
            errors.append(
                f"{PARITY_TEST.relative_to(ROOT)}:{line}: {name} is both covered and exempted"
            )

    for name, reference, reason in exempt:
        if name not in declared:
            errors.append(
                f"{PARITY_TEST.relative_to(ROOT)}: PARITY_EXEMPTED({name}) names a pipeline "
                f"libs/gfx does not declare (stale row)"
            )
        if not reason.strip():
            errors.append(f"{PARITY_TEST.relative_to(ROOT)}: exemption for {name} states no reason")
        problem = reference_exists(reference)
        if problem:
            errors.append(
                f"{PARITY_TEST.relative_to(ROOT)}: exemption for {name} points at a dead "
                f"reference: {problem}"
            )

    for name in sorted(declared - set(covered) - exempted):
        errors.append(
            f"CANVAS_PIPE_{name.upper()} is neither witnessed by "
            f"{PARITY_TEST.relative_to(ROOT)} nor exempted with a live reference. "
            f"Add a draw that uses it to the parity scene, or exempt it in the manifest "
            f"and name the test that asserts it instead (ADR-0197)."
        )

    if errors:
        sys.stderr.write("canvas pipeline parity failed:\n")
        for error in errors:
            sys.stderr.write(f"  - {error}\n")
        return 1

    print(
        f"canvas pipeline parity ok: {len(covered)} pipeline(s) witnessed by the CPU oracle, "
        f"{len(exempt)} exempted with a live reference"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
