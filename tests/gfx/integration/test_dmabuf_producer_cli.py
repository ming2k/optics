"""Check the release verifier's input rejection without requiring a GPU."""

from pathlib import Path
import os
import subprocess
import sys
import tempfile


def expect_failure(args, descriptors, diagnostic):
    result = subprocess.run(
        args, pass_fds=descriptors, capture_output=True, text=True, timeout=10,
    )
    if result.returncode != 1 or diagnostic not in result.stderr:
        raise SystemExit(f"expected exit 1 with {diagnostic!r}, got "
                         f"{result.returncode}:\n{result.stderr}")


with tempfile.TemporaryDirectory() as work, tempfile.TemporaryFile() as luma, \
        tempfile.TemporaryFile() as chroma:
    y, uv = luma.fileno(), chroma.fileno()
    reference = Path(work) / "reference.rgba"
    args = [sys.argv[1], "--producer", os.devnull, "2", "2", "0",
            str(y), "0", "2", str(uv), "0", "2", str(reference)]

    expect_failure(args[:2], (), "usage:")
    shared = args.copy()
    shared[9] = str(y)
    expect_failure(shared, (y,), "same allocation")

    y_dup = os.dup(y)
    try:
        dup_shared = args.copy()
        dup_shared[9] = str(y_dup)
        expect_failure(dup_shared, (y, y_dup), "same allocation")
    finally:
        os.close(y_dup)

    overflow = args.copy()
    overflow[3] = "4294967295"
    overflow[4] = "4294967295"
    expect_failure(overflow, (y, uv), "dimensions overflow reference size")

    reference.write_bytes(b"\x00" * 15)
    expect_failure(args, (y, uv), "regular reference file of 16 bytes")
    reference.write_bytes(b"\x00" * 17)
    expect_failure(args, (y, uv), "regular reference file of 16 bytes")
    reference.write_bytes(bytes((200, 10, 0, 255)) * 4)
    expect_failure(args, (y, uv), "varied colour pixels")
    reference.write_bytes(bytes((200, 10, 0, 254)) * 4)
    expect_failure(args, (y, uv), "alpha must be opaque")
