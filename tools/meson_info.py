"""Read the configured desktop build's Meson introspection data."""

import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


class Build:
    def __init__(self, directory: Path):
        self.directory = directory.resolve()
        self.info = self.directory / "meson-info"
        metadata = json.loads((self.info / "meson-info.json").read_bytes())
        if metadata["error"] or Path(metadata["directories"]["source"]).resolve() != ROOT:
            raise ValueError(f"{directory}: reconfigure this checkout with Meson")
        self.options = {o["name"]: o["value"] for o in self.read("buildoptions")
                        if not o.get("subproject")}
        self.vulkan = self.read("machines")["host"]["system"] == "linux"
        self.text = self.options["text"]

    def read(self, name: str):
        return json.loads((self.info / f"intro-{name}.json").read_bytes())
