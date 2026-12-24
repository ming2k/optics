"""Exercise the offline link and audience checks on isolated miniature trees."""

import sys
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import check_doc_links as gate


class DocumentationLinks(unittest.TestCase):
    def setUp(self):
        temp = TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()

    def write(self, name, content=""):
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(content, encoding="utf-8")

    def test_relative_links_and_heading_slugs(self):
        self.write("docs/adr/design notes.md", "# `One_two` — Three!\n## API\n## API\n")
        self.write("docs/assets/scene(2).png")
        self.write("docs/explanation/topic.md", """\
# Overview
[Here](#overview) and [details](<../adr/design notes.md#one_two--three>).
[Read the
decision](../adr/design%20notes.md?plain=1#api-1 "Duplicate heading").
![Scene](../assets/scene(2).png)
[Sources][adr] and [external](https://example.org/#unverified).
[adr]: ../adr/
""")
        self.assertEqual(gate.check_links(self.root), [])

    def test_portable_paths_only(self):
        self.write("docs/topic.md", r"""[Drive](C:/tmp/guide.md)
[Local](file:///home/user/guide.md)
[Backslash](..\README.md)
[Encoded](..%5CREADME.md)
""")
        self.assertEqual(len(gate.check_links(self.root)), 4)

    def test_required_routes_ignore_labels_and_unrelated_pages(self):
        self.write("docs/governance.md", "## Decisions")
        self.write("docs/topic.md", "[Policy](governance.md)")
        self.write("README.md", "[Current policy](docs/./governance.md#decisions)")
        self.write("CHANGELOG.md", "[Start][policy]\n\n[policy]: docs/governance.md")
        routes = {("README.md", gate.CHARTER), ("CHANGELOG.md", gate.CHARTER)}
        self.assertEqual(gate.check_links(self.root, routes), [])
        for content in (
            "",
            "`[Start](docs/governance.md)`",
            "<!-- [Start](docs/governance.md) -->",
            "![Start](docs/governance.md)",
            "[policy]: docs/governance.md",
            "[Index](docs/topic.md)",
        ):
            with self.subTest(content=content):
                self.write("CHANGELOG.md", content)
                self.assertEqual(gate.check_links(self.root, routes), [
                    "CHANGELOG.md: missing entry point link to docs/governance.md"
                ])

    def test_root_scan_is_limited_to_project_documents(self):
        self.write("NOTES.md", "[Private](missing.md)")
        self.write("CHANGELOG.md", "[Release](docs/missing.md)")
        self.write("README.md", "[Reference](NOTES.md#section)")
        self.assertEqual(gate.check_links(self.root), [
            "CHANGELOG.md:1: docs/missing.md: missing target",
            "README.md:1: NOTES.md#section: outside project documentation",
        ])

    def test_list_continuations_and_inline_comments(self):
        self.write("docs/dev/guide.md")
        self.write("docs/tutorials/topic.md", """\
Ignore <!-- [retired](old.md) --> and `<!--`.
1. A list item
    [Internal](../dev/guide.md)

See <!-- hidden
[bad](old.md)
--> [other](gone.md).
""")
        errors = gate.check_links(self.root)
        self.assertEqual(len(errors), 2)
        self.assertIn("topic.md:3: ../dev/guide.md: public", errors[0])
        self.assertIn("topic.md:7: gone.md: missing target", errors[1])

    def test_missing_files_and_anchors_at_source_lines(self):
        self.write("tools/README.md", "# Tools\n[Go](#gone) ![Image](missing.png)\n")
        self.write("examples/showcase/README.md", "[Ref][guide]\n[guide]: missing.md\n")
        self.write("README.md", "[Outside](../other-repo.md)\n")
        errors = gate.check_links(self.root)
        self.assertEqual(len(errors), 4)
        for issue in (
            "README.md:2: #gone: missing heading",
            "missing.png: missing target",
            "README.md:2: missing.md: missing target",
            "other-repo.md: expected",
        ):
            self.assertTrue(any(issue in error for error in errors), errors)

    def test_normalized_public_destinations(self):
        self.write("docs/dev/internal.md")
        self.write("docs/dev/guide.md", "[Details](internal.md)")
        self.write("docs/index.md", "[Contributor guide](dev/guide.md)")
        for section in ("tutorials", "how-to", "reference", "explanation"):
            with self.subTest(section=section):
                page = f"docs/{section}/nested/topic.md"
                self.write(page, """\
[Private][p] [Folder](
  ../../dev/)
[p]:
  ../../adr/../%64ev/internal.md?view=1
""")
                errors = gate.check_links(self.root)
                self.assertEqual(len(errors), 2)
                for error in errors:
                    self.assertIn("must not link to docs/dev", error)
                self.write(page, "[Allowed](../../index.md)")
        self.assertEqual(gate.check_links(self.root), [])

    def test_skip_code_and_reject_headings_inside_it(self):
        self.write("docs/topic.md", """\
``a ` [link](missing.md)`` and `[other](missing.md)`

    [example](missing.md)

> ````md
> ```
> # Fake
> [snippet](missing.md)
> ````
<!--
[old page](missing.md)
-->
~~~
[ref]: missing.md
~~~
[Check](#fake)
""")
        errors = gate.check_links(self.root)
        self.assertEqual(len(errors), 1)
        self.assertIn("#fake: missing heading", errors[0])


if __name__ == "__main__":
    unittest.main()
