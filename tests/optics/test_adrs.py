"""Exercise the ADR lifecycle on small, independent repositories."""

import sys
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import check_adrs as gate


class DecisionRecords(unittest.TestCase):
    def setUp(self):
        temp = TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.index = self.root / "index.md"
        self.intro = "# Decisions\n\nHuman introduction.\n\n## Records\n"
        self.index.write_text(self.intro, encoding="utf-8")

    def record(self, number, status="accepted", successor=None, amends=()):
        path = self.root / f"{number}-topic.md"
        display = status.capitalize()
        if successor:
            display += f" by [ADR-{successor}]({successor}-topic.md)"
        path.write_text(f"""---
id: ADR-{number}
title: "Topic | {number}"
status: {status}
date: 2026-01-01
scope: [docs]
amends: [{', '.join('ADR-' + target for target in amends)}]
superseded_by: {('ADR-' + successor) if successor else 'null'}
negative_knowledge: false
---

# {number}. Topic

- Status: {display}
- Decider: Project maintainer
- Decision record: Reviewed on 2026-01-01
""", encoding="utf-8")
        return path

    def test_generated_table_is_current_and_retains_the_introduction(self):
        self.record("0001", "superseded", "0002")
        self.record("0002", "superseded", "0003")
        self.record("0003")
        self.record("0004", amends=["0003"])
        self.record("0005", "draft", amends=["0003"])
        self.record("0006", "rejected", amends=["0003"])
        with self.assertRaisesRegex(ValueError, "stale"):
            gate.check(self.root)
        self.assertEqual(self.index.read_text(encoding="utf-8"), self.intro)
        self.assertEqual(gate.check(self.root, write=True), 6)
        text = self.index.read_text(encoding="utf-8")
        self.assertTrue(text.startswith(self.intro))
        self.assertIn("Superseded by [0002](0002-topic.md)", text)
        self.assertIn(r"[Topic \| 0003](0003-topic.md) | Accepted | [0004](0004-topic.md) |", text)
        self.assertEqual(gate.check(self.root), 6)
        self.record("0005", amends=["0003"])
        with self.assertRaisesRegex(ValueError, "stale"):
            gate.check(self.root)

    def test_protect_handwritten_content(self):
        self.record("0001")
        self.index.write_text(self.intro + "Keep this.\n", encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "only the table"):
            gate.check(self.root, write=True)
        self.assertIn("Keep this.", self.index.read_text(encoding="utf-8"))

    def test_duplicate_record(self):
        path = self.record("0001")
        (self.root / "0001-other.md").write_bytes(path.read_bytes())
        with self.assertRaisesRegex(ValueError, "duplicate identifier"):
            gate.check(self.root)

    def test_inconsistent_fields_prevent_generation(self):
        path = self.record("0001")
        original = path.read_text(encoding="utf-8")
        for old, new in [
            ("id: ADR-0001", "id: ADR-0002"),
            ("# 0001.", "# 0002."),
            ("Status: Accepted", "Status: Draft"),
            ("status: accepted", "status: proposed"),
            ("status: accepted", "status: draft\nstatus: accepted"),
            ("amends: []", "amends: ADR-0002"),
            ("amends: []", "amends: [ADR-0002, ADR-0002]"),
            ("2026-01-01", "2026-02-31"),
            ("---", ""),
        ]:
            with self.subTest(new=new), self.assertRaises(ValueError):
                path.write_text(original.replace(old, new), encoding="utf-8")
                gate.check(self.root, write=True)
        self.assertEqual(self.index.read_text(encoding="utf-8"), self.intro)

    def test_decided_records_require_explicit_attribution_since_adoption(self):
        for status in ("accepted", "rejected"):
            path = self.record("0216", status)
            original = path.read_text(encoding="utf-8")
            for label in ("Decider", "Decision record"):
                for replacement in ("Pending", " ", None):
                    with self.subTest(status=status, label=label, value=replacement):
                        lines = original.splitlines()
                        line = next(s for s in lines if s.startswith(f"- {label}:"))
                        new = f"- {label}: {replacement}" if replacement else ""
                        path.write_text(original.replace(line, new), encoding="utf-8")
                        with self.assertRaisesRegex(ValueError, label):
                            gate.check(self.root, write=True)
        draft = self.record("0216", "draft")
        draft.write_text(draft.read_text(encoding="utf-8").split("- Decider:")[0], encoding="utf-8")
        self.assertEqual(gate.check(self.root, write=True), 1)

    def test_invalid_successor(self):
        self.record("0001", "superseded")
        with self.assertRaisesRegex(ValueError, "direct successor"):
            gate.check(self.root)
        self.record("0001", "accepted", "0002")
        with self.assertRaisesRegex(ValueError, "only superseded"):
            gate.check(self.root)
        path = self.record("0001", "superseded", "0002")
        original = path.read_text(encoding="utf-8")
        for old, new in [("[ADR-0002]", "[ADR-0003]"), ("0002-topic.md", "0003-topic.md")]:
            path.write_text(original.replace(old, new), encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "display the direct successor"):
                gate.check(self.root)

    def test_invalid_targets(self):
        for status in [None, "draft", "rejected"]:
            if status:
                self.record("0002", status)
            for args in [("superseded", "0002"), ("accepted", None, ["0002"])]:
                with self.subTest(status=status, args=args), self.assertRaisesRegex(ValueError, "ADR-0002"):
                    self.record("0001", *args)
                    gate.check(self.root)

    def test_conflicting_and_cyclic_relationships(self):
        self.record("0001", "superseded", "0002")
        self.record("0002", amends=["0001"])
        with self.assertRaisesRegex(ValueError, "both amend and replace"):
            gate.check(self.root)
        self.record("0002", "superseded", "0001")
        with self.assertRaisesRegex(ValueError, "cyclic"):
            gate.check(self.root)
        self.record("0001", "superseded", "0002", ["0003"])
        self.record("0002")
        self.record("0003", amends=["0002"])
        with self.assertRaisesRegex(ValueError, "cyclic"):
            gate.check(self.root)
        self.record("0003", amends=["0003"])
        with self.assertRaisesRegex(ValueError, "cyclic"):
            gate.check(self.root)


if __name__ == "__main__":
    unittest.main()
