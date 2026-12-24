#!/usr/bin/env python3
"""Validate ADRs and check or regenerate the table in docs/adr/index.md."""

from __future__ import annotations

import argparse
import json
import re
import sys
from dataclasses import dataclass
from datetime import date
from graphlib import CycleError, TopologicalSorter
from pathlib import Path

ADR_DIR = Path(__file__).resolve().parents[1] / "docs/adr"
ID = r"ADR-[0-9]{4}"
HEADING = "## Records\n"
# ADR-0216 adopted recorded outcomes. Earlier decisions retain their original attribution.
FIRST_RECORDED_OUTCOME = "0216"


@dataclass(frozen=True)
class Record:
    path: Path
    title: str
    status: str
    successor: str | None
    amends: tuple[str, ...]


def read_record(path: Path) -> Record:
    """Read the template's flat, one-field-per-line frontmatter."""
    text = path.read_text(encoding="utf-8")
    header, end, body = text.removeprefix("---\n").partition("\n---\n")
    if not text.startswith("---\n") or not end:
        raise ValueError("expected frontmatter delimited by ---")
    fields = {}
    for line in header.splitlines():
        key, sep, value = line.partition(": ")
        if not sep or not value or key in fields:
            raise ValueError(f"invalid or duplicate field {key!r}")
        fields[key] = value

    number = path.name[:4]
    if not re.fullmatch(r"[0-9]{4}-[a-z0-9-]+\.md", path.name) or number == "0000":
        raise ValueError("expected NNNN-short-title.md starting at 0001")
    if fields["id"] != f"ADR-{number}" or not re.match(rf"\s*# (?:ADR-)?{number}\b", body):
        raise ValueError("identifier, heading and filename must agree")
    title = json.loads(fields["title"])
    if not isinstance(title, str) or not title.strip() or "\n" in title:
        raise ValueError("expected a double-quoted title on one line")
    if date.fromisoformat(fields["date"]).isoformat() != fields["date"]:
        raise ValueError("expected YYYY-MM-DD")

    status = fields["status"]
    if status not in {"draft", "accepted", "rejected", "superseded"}:
        raise ValueError(f"unknown status {status!r}")
    successor = fields["superseded_by"]
    if status == "superseded":
        if not re.fullmatch(ID, successor):
            raise ValueError("superseded records require a direct successor")
    elif successor != "null":
        raise ValueError("only superseded records may have a successor")
    else:
        successor = None

    summary = body.split("\n## ", 1)[0]
    lines = re.findall(r"^- Status: (.+)$", summary, re.MULTILINE)
    if len(lines) != 1 or not re.match(rf"{status.capitalize()}\b", lines[0]):
        raise ValueError("displayed status must match frontmatter")
    if successor:
        link = rf"\[{successor}\]\({successor[4:]}-[a-z0-9-]+\.md\)"
        if not re.match(rf"Superseded by {link}", lines[0]):
            raise ValueError(f"display the direct successor {successor} and link its file")
    if number >= FIRST_RECORDED_OUTCOME and status != "draft":
        for label in ("Decider", "Decision record"):
            values = re.findall(rf"^- {label}: (.*)$", summary, re.M)
            if len(values) != 1 or values[0].strip().casefold() in {"", "pending"}:
                raise ValueError(f"{label} required for a decided ADR")

    raw = fields.get("amends", "[]")
    if not re.fullmatch(rf"\[(?:{ID}(?:, *{ID})*)?\]", raw):
        raise ValueError("amends must be a list of ADR identifiers")
    amends = tuple(re.findall(ID, raw))
    if len(set(amends)) != len(amends):
        raise ValueError("duplicate amendment target")
    return Record(path, title, status, successor, amends)


def validate(records: dict[str, Record]) -> None:
    # The two fields point in opposite directions. Order both from old to new.
    graph = TopologicalSorter()
    for key, record in records.items():
        for target in record.amends + ((record.successor,) if record.successor else ()):
            if target not in records or records[target].status not in {"accepted", "superseded"}:
                raise ValueError(f"{key}: {target} must reference a previously accepted decision")
        if record.successor:
            graph.add(record.successor, key)
        for target in record.amends:
            if records[target].successor == key:
                raise ValueError(f"{key}: cannot both amend and replace {target}")
            graph.add(key, target)
    try:
        graph.prepare()
    except CycleError as exc:
        raise ValueError("cyclic ADR relationships: " + " -> ".join(exc.args[1])) from exc


def table(records: dict[str, Record]) -> str:
    def link(key: str) -> str:
        return f"[{key[4:]}]({records[key].path.name})"

    amended_by = {key: [] for key in records}
    for key, record in records.items():
        if record.status == "accepted":
            for target in record.amends:
                amended_by[target].append(link(key))

    rows = [
        "| # | Decision | Status | Amended by |",
        "|---|---|---|---|",
    ]
    for key, record in records.items():
        title = re.sub(r"([\[\]|])", r"\\\1", record.title)
        status = record.status.capitalize()
        if record.successor:
            status += f" by {link(record.successor)}"
        links = ", ".join(amended_by[key])
        rows.append(f"| {key[4:]} | [{title}]({record.path.name}) | {status} | {links} |")
    return "\n".join(rows) + "\n"


def check(directory: Path, write: bool = False) -> int:
    records = {}
    for path in sorted(directory.glob("*.md")):
        if path.name in {"index.md", "template.md"}:
            continue
        key = f"ADR-{path.name[:4]}"
        if key in records:
            raise ValueError(f"{path.name}: duplicate identifier {key}")
        try:
            records[key] = read_record(path)
        except (KeyError, ValueError) as exc:
            raise ValueError(f"{path.name}: {exc}") from exc
    if not records:
        raise ValueError("missing decision records")
    validate(records)

    index = directory / "index.md"
    text = index.read_text(encoding="utf-8")
    intro, heading, current = text.partition("\n" + HEADING)
    if not heading or any(line and not line.startswith("|") for line in current.splitlines()):
        raise ValueError("index.md: expected a final '## Records' section containing only the table")
    expected = intro + heading + "\n" + table(records)
    if text != expected:
        if not write:
            raise ValueError("index.md is stale, run python3 tools/check_adrs.py --write")
        index.write_text(expected, encoding="utf-8", newline="\n")
    return len(records)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--write", action="store_true", help="regenerate the index after validation")
    args = parser.parse_args()
    try:
        count = check(ADR_DIR, args.write)
    except (OSError, ValueError) as error:
        sys.exit(f"docs/adr: {error}")
    print(f"Verified {count} decisions and their index.")
