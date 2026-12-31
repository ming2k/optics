#!/usr/bin/env python3
# Copyright (c) 2026 Ming Li and Optics contributors
# SPDX-License-Identifier: MIT
"""Stage the verified Optics release matching a consumer's Cargo.lock."""

import argparse
import hashlib
import io
import json
from pathlib import Path
import re
import shutil
import subprocess
import tarfile
import tempfile
import tomllib

REPO = "https://github.com/formastack/optics"
ARCHIVE = ".optics-source.tar.xz"
CRATES = {"optics-build", "optics-gfx", "optics-gfx-sys", "optics-text", "optics-text-sys"}


def read_pin(lockfile):
    packages = tomllib.loads(lockfile.read_text(encoding="utf-8"))["package"]
    pins = {(p["version"], p.get("source")) for p in packages if p["name"] in CRATES}
    if len(pins) != 1:
        raise ValueError("Expected one Optics version and source in Cargo.lock")
    version, source = pins.pop()
    if not re.fullmatch(r"\d+\.\d+\.\d+", version):
        raise ValueError(f"Expected a stable Optics release, found {version}")
    commit = (source or "").partition("#")[2]
    if re.fullmatch("[0-9a-f]{40}", commit):
        for selector in (f"tag=v{version}", f"rev={commit}"):
            if source == f"git+{REPO}?{selector}#{commit}":
                return version, selector, commit
    raise ValueError(f"Expected a matching Optics release tag or full revision, found {source}")


def check_tree(root, version, commit):
    manifest = json.loads((root / "libs/gfx/generated/manifest.json").read_text(encoding="utf-8"))
    package = tomllib.loads((root / "Cargo.toml").read_text(encoding="utf-8"))["workspace"]["package"]
    if package["version"] != version or manifest["version"] != version:
        raise ValueError(f"Expected Optics {version} sources and shaders")
    # The first split SDK predates the release revision file.
    revision = root / "REVISION"
    if revision.is_file() and revision.read_text().strip() != commit:
        raise ValueError("Optics archive revision differs from Cargo.lock")
    for name in CRATES:
        crate = root / "crates" / name
        if not (crate / "Cargo.toml").is_file() or not (crate / ".cargo-checksum.json").is_file():
            raise ValueError(f"Missing Cargo package or checksums for {name}")


def populate(root, sha256, version, config, *, reuse):
    # Revalidate the entire extracted tree against the pinned bytes. Cargo's
    # own checksums cover only the Rust crates, excluding C and shader inputs.
    archive = (root / ARCHIVE).read_bytes()
    if hashlib.sha256(archive).hexdigest() != sha256:
        raise ValueError("Optics archive checksum mismatch")
    expected = {ARCHIVE, "source.toml"}
    with tarfile.open(fileobj=io.BytesIO(archive), mode="r:xz") as tar:
        for member in tar:
            name = Path(member.name)
            if (name.anchor or ".." in name.parts or name.parts[:1] != (f"optics-{version}",)
                    or not (member.isdir() or member.isfile())):
                raise ValueError(f"Unexpected archive entry: {member.name}")
            if member.isdir():
                continue
            relative = Path(*name.parts[1:])
            if relative.as_posix() in expected:
                raise ValueError(f"Duplicate or reserved archive entry: {member.name}")
            expected.add(relative.as_posix())
            target = root / relative
            data = tar.extractfile(member).read()
            if reuse:
                if target.read_bytes() != data:
                    raise ValueError(f"Modified Optics source: {relative}")
            else:
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_bytes(data)
                if member.mode & 0o111:
                    target.chmod(0o755)
    source = root / "source.toml"
    if reuse:
        if source.read_bytes() != config:
            raise ValueError("Optics source configuration differs from the requested pin or directory")
        for path in root.rglob("*"):
            if path.is_symlink() or (not path.is_dir() and path.relative_to(root).as_posix() not in expected):
                raise ValueError(f"Unexpected Optics source: {path}")
    else:
        source.write_bytes(config)


def prepare(args):
    version, selector, commit = read_pin(args.lockfile)
    dest = args.dest.resolve()
    crates = json.dumps(str(dest / "crates"), ensure_ascii=False)
    key, value = selector.split("=")
    config = f"""[source.optics]
git = "{REPO}"
{key} = "{value}"
replace-with = "optics-archive"

[source.optics-archive]
directory = {crates}
""".encode()
    digest = args.sha256
    if digest is None:
        manifest = args.lockfile.with_name("Cargo.toml")
        try:
            digest = tomllib.loads(manifest.read_text(encoding="utf-8"))["workspace"]["metadata"]["optics"]["sha256"]
        except KeyError as error:
            raise ValueError(f"Pass --sha256 or set workspace.metadata.optics.sha256 in {manifest}") from error
    if not isinstance(digest, str) or not re.fullmatch("[0-9a-f]{64}", digest):
        raise ValueError("Expected the trusted SHA-256 of the Optics release archive")
    if not dest.exists():
        if args.offline and not args.archive:
            raise ValueError(f"No staged Optics source in {dest}. Pass --archive for offline setup.")
        dest.parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=dest.parent) as tmp:
            root = Path(tmp) / "stage"
            root.mkdir()
            archive = root / ARCHIVE
            if args.archive:
                shutil.copyfile(args.archive, archive)
            else:
                url = f"{REPO}/releases/download/v{version}/optics-{version}.tar.xz"
                subprocess.run(["curl", "-fsSL", "--max-time", "120", "--retry", "3",
                                "-o", archive, url], check=True)
            populate(root, digest, version, config, reuse=False)
            check_tree(root, version, commit)
            try:
                root.rename(dest)
                return dest / "source.toml"
            except OSError:
                # A concurrent caller may have completed the same staging.
                if not dest.is_dir():
                    raise
    populate(dest, digest, version, config, reuse=True)
    check_tree(dest, version, commit)
    return dest / "source.toml"


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("dest", type=Path, help="new or previously verified extraction directory")
    parser.add_argument("--lockfile", type=Path, default=Path("Cargo.lock"))
    parser.add_argument("--sha256", help="trusted archive SHA-256 (default: workspace.metadata.optics.sha256)")
    parser.add_argument("--archive", type=Path, help="stage from a local .tar.xz without network access")
    parser.add_argument("--offline", action="store_true", help="require an existing verified cache or --archive")
    try:
        print(prepare(parser.parse_args()))
    except (OSError, ValueError, KeyError, tarfile.TarError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"Cannot stage Optics: {error}\n")
