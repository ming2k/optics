"""Add Cargo directory-source checksums to the staged Optics workspace."""

import hashlib
import json
import os
from pathlib import Path


def checksums(root):
    files = {}
    for path in sorted(root.rglob("*")):
        if path.is_file() and path != root / ".cargo-checksum.json":
            files[path.relative_to(root).as_posix()] = hashlib.sha256(path.read_bytes()).hexdigest()
    return {"package": None, "files": files}


if __name__ == "__main__":
    crates = Path(os.environ["MESON_DIST_ROOT"]) / "crates"
    for manifest in crates.glob("*/Cargo.toml"):
        root = manifest.parent
        with (root / ".cargo-checksum.json").open("x", encoding="utf-8") as out:
            json.dump(checksums(root), out, sort_keys=True)
            out.write("\n")
