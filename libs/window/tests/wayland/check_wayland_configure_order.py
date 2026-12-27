"""Check the real xdg-shell requests made by the blocked-presenter probe."""

import os
import re
import subprocess
import sys


# A validation layer can report to either stream without changing exit status.
# Ignore ordinary driver banners and unrelated XKB/locale errors.
VALIDATION = re.compile(
    r"\b(?:validation[ \t]+error\b(?=[ \t]*(?:[:(\[]|$))|VUID-[\w-]+|SYNC-HAZARD\b)",
    re.IGNORECASE | re.MULTILINE,
)


def check(log: str) -> None:
    # Wayland uses '@' or '#' between interface name and object ID.
    role = re.search(r"\.get_xdg_surface\(new id (xdg_surface[@#]\d+), (wl_surface[@#]\d+)\)", log)
    if not role:
        raise ValueError("missing main surface in WAYLAND_DEBUG output")
    xdg, surface = role.groups()
    resize = log.index("probe: expanded resize")
    new_frame = log.index("probe: submitting expanded frame", resize)
    # The resize callback runs synchronously inside the configure listener.
    configures = list(re.finditer(rf"{xdg}\.configure\((\d+)\)", log))
    current = sum(event.start() < resize for event in configures) - 1
    if current < 0:
        raise ValueError("resize callback without a main surface configure")
    # The client can coalesce this configure with a subsequent one.
    serials = {event[1] for event in configures[current:]}
    acks = [
        event.start()
        for event in re.finditer(rf"{xdg}\.ack_configure\((\d+)\)", log)
        if event[1] in serials
    ]
    commits = [event.start() for event in re.finditer(rf"{surface}\.commit\(\)", log)]
    if not acks:
        raise ValueError("no acknowledgement for the new size")
    # Ignore pacing commits before the new buffer arrives. Once acknowledged,
    # the very next commit must carry that buffer.
    attach = re.compile(rf"{surface}\.attach\(wl_buffer[@#]").search(log, new_frame)
    if not attach:
        raise ValueError("missing new buffer attachment for the expanded surface")
    first_new = next((commit for commit in commits if commit > attach.start()), None)
    if first_new is None or acks[0] > first_new:
        raise ValueError("missing acknowledged expanded frame commit")
    if any(acks[0] < commit < first_new for commit in commits):
        raise ValueError("old frame committed after acknowledging the expanded size")


def main() -> int:
    probe = subprocess.run(
        [sys.argv[1]],
        env=dict(os.environ, WAYLAND_DEBUG="client"),
        capture_output=True,
        text=True,
        errors="replace",
        timeout=20,
    )
    # A genuine validation failure takes precedence even over an eventual
    # skip (e.g. a working GPU but a compositor denying maximization).
    failures = []
    for name, output in (("stdout", probe.stdout), ("stderr", probe.stderr)):
        if VALIDATION.search(output):
            failures.append(f"Vulkan validation failure on {name}")
    if not failures and probe.returncode == 77:
        reason = next(
            (line for line in probe.stderr.splitlines() if line.startswith("SKIP ")),
            probe.stdout.strip() or "SKIP Wayland probe unavailable",
        )
        print(reason, file=sys.stderr)
        return 77
    if probe.returncode == 0:
        try:
            check(probe.stderr)
        except ValueError as error:
            failures.append(str(error))
    if failures or probe.returncode:
        if probe.stdout:
            print(probe.stdout, file=sys.stderr)
        for line in probe.stderr.splitlines():
            # Drop unrelated Wayland traffic, preserving multi-line diagnostics.
            if not re.match(r"^\[\s*\d+\.\d+\]", line) or re.search(
                r"probe:|xdg_surface|xdg_toplevel[@#]|wl_surface[@#]\d+\.(attach|commit)", line
            ) or VALIDATION.search(line):
                print(line, file=sys.stderr)
        for failure in failures:
            print(f"FAIL: {failure}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
