"""Check pinned Wayland event slots. Only the Meson update target reads XML."""

import json
import os
import re
import sys
import tempfile
import tomllib
import unittest
import xml.etree.ElementTree as ET
from collections.abc import Iterator
from pathlib import Path

ROOT = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(ROOT / "tools"))
from c_source import strip_comments

CONTRACT_REL = Path("libs/window/protocol/listeners.toml")
BACKEND_DIR = Path("libs/window/src")
SKIP_DIR_NAMES = {".git", "subprojects", "vendor", "target", "node_modules"}

# Match the declaration first so an unsupported initializer cannot hide a table.
TABLE = re.compile(
    r"(?P<mods>(?:\b(?:static|const|volatile|inline)\s+)*)"
    r"\bstruct\s+(?P<iface>\w+)_listener\s+(?P<var>\w+)\b"
)
INITIALIZER = re.compile(r"\s*=\s*\{([^{}]*)\}")
CALLBACK = re.compile(r"\.(\w+)\s*=\s*&?\s*(?!(?:nullptr|NULL)\b)[A-Za-z_]\w*")


def listener_tables(root: Path) -> Iterator[tuple[str, str, str]]:
    """Yield the diagnostic location, interface and initializer of each table."""
    for directory, dirs, files in os.walk(root):
        dirs[:] = sorted(d for d in dirs if d not in SKIP_DIR_NAMES and not d.startswith("build"))
        for name in sorted(files):
            if not name.endswith(".c"):
                continue
            path = Path(directory) / name
            raw = path.read_text(encoding="utf-8")
            if "_listener" not in raw:
                continue
            code = strip_comments(raw)
            for table in TABLE.finditer(code):
                line = code.count("\n", 0, table.start()) + 1
                where = f"{path.relative_to(root)}:{line}: {table['var']} ({table['iface']}_listener)"
                init = INITIALIZER.match(code, table.end())
                if not init or "const" not in table["mods"].split():
                    raise ValueError(f"{where}: expected one const table with a flat initializer")
                yield where, table["iface"], init[1]


def event_names(path: Path, iface: str, events: object) -> list[str]:
    if (not isinstance(events, list) or not events
            or not all(isinstance(e, str) and e for e in events)
            or len(set(events)) != len(events)):
        raise ValueError(f"{path}: expected unique event names for {iface}")
    return events


def load_contract(path: Path) -> dict[str, set[str]]:
    with path.open("rb") as stream:
        events = tomllib.load(stream).get("events")
    if not isinstance(events, dict) or not events:
        raise ValueError(f"{path}: missing [events]")
    return {name: set(event_names(path, name, names)) for name, names in events.items()}


def check_listeners(root: Path) -> list[str]:
    errors = []
    try:
        contract = load_contract(root / CONTRACT_REL)
        tables = list(listener_tables(root))
    except (OSError, ValueError) as exc:
        return [str(exc)]
    if not tables:
        return [f"{BACKEND_DIR}: no Wayland listener tables found"]

    for where, iface, body in tables:
        if iface not in contract:
            errors.append(f"{where}: missing contract, review {CONTRACT_REL}")
            continue
        slots = set()
        for field in body.strip().removesuffix(",").split(","):
            callback = CALLBACK.fullmatch(field.strip())
            if not callback:
                errors.append(f"{where}: expected a named callback in {field.strip()!r}")
            elif callback[1] in slots:
                errors.append(f"{where}: duplicate slot {callback[1]!r}")
            else:
                slots.add(callback[1])
        for event in sorted(contract[iface] - slots):
            errors.append(f"{where}: missing callback for {event!r}")
        for slot in sorted(slots - contract[iface]):
            errors.append(f"{where}: unknown slot {slot!r}, review {CONTRACT_REL}")
    return errors


def regenerate_contract(root: Path, version: str, protocols: list[Path]) -> None:
    used = {iface for _, iface, _ in listener_tables(root)}
    if not used:
        raise ValueError("no listener tables found, leaving contract untouched")
    events = {}
    for path in protocols:
        for interface in ET.parse(path).iter("interface"):
            name = interface.get("name")
            if name in used and name not in events:
                names = [e.get("name") for e in interface.findall("event")]
                events[name] = event_names(path, name, names)
    missing = used - events.keys()
    if missing:
        raise ValueError("missing Wayland protocol XML for " + ", ".join(sorted(missing)))

    lines = [
        "# All events, including those above the bound version (ADR-0145).",
        "# Run meson compile -C build update-wayland-listeners and review the diff.",
        "",
        f'corpus = "wayland-protocols {version}"',
        "",
        "[events]",
    ]
    lines.extend(f"{name} = {json.dumps(events[name])}" for name in sorted(events))
    (root / CONTRACT_REL).write_text("\n".join(lines) + "\n", encoding="utf-8")


class WaylandListeners(unittest.TestCase):
    def test_repository(self):
        errors = check_listeners(ROOT)
        self.assertFalse(errors, "\n".join(errors))


class ListenerContract(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.source = self.root / BACKEND_DIR / "listener.c"
        self.source.parent.mkdir(parents=True)
        contract = self.root / CONTRACT_REL
        contract.parent.mkdir(parents=True)
        contract.write_text('[events]\nwl_callback = ["done"]\n', encoding="utf-8")

    def test_callback_required(self):
        for value in ("nullptr", "NULL", "0", "(void *)0", "on_done", "&on_done"):
            with self.subTest(value=value):
                self.source.write_text(
                    "static const struct wl_callback_listener listener = {"
                    f".done = /* completion */ {value},"
                    "};", encoding="utf-8",
                )
                errors = check_listeners(self.root)
                if value.endswith("on_done"):
                    self.assertEqual(errors, [])
                else:
                    self.assertTrue(any("'done'" in error for error in errors), errors)

    def test_invalid_table_beside_valid_table(self):
        valid = "const struct wl_callback_listener first = {.done = callback};\n"
        for other in (
            "struct wl_callback_listener other = {.done = f};",
            "const struct wl_callback_listener other;",
            "const struct wl_callback_listener other[] = {{.done = f}};",
            "const struct wl_unknown_listener other = {.done = f};",
            "const struct wl_callback_listener other = {/* .done = f */};",
            "const struct wl_callback_listener other = {.done = f, .extra = f};",
            "const struct wl_callback_listener other = {.done = f, .done = nullptr};",
        ):
            with self.subTest(other=other):
                self.source.write_text(valid + other, encoding="utf-8")
                self.assertTrue(any("other" in e for e in check_listeners(self.root)))


if __name__ == "__main__":
    if sys.argv[1:2] == ["--update"]:
        regenerate_contract(ROOT, sys.argv[2], [Path(p) for p in sys.argv[3:]])
    else:
        unittest.main()
