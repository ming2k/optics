#!/usr/bin/env python3
"""Save an Optics Wayland trace while the application is still running."""

import argparse
import errno
import math
import os
from pathlib import Path
import signal
import socket
import subprocess
import sys
import tempfile
import time
from time import monotonic

_HEADER_PREFIX = b"# optics Wayland pacing "
_SHUTDOWN_GRACE_SECONDS = 3.0


def _drain_nonblocking(reader, stream):
    seen_header = False
    reader.setblocking(False)
    try:
        while True:
            try:
                message = reader.recv(4096)
            except BlockingIOError:
                break
            if not message:
                break
            seen_header |= message.startswith(_HEADER_PREFIX)
            stream.write(message)
    finally:
        reader.settimeout(0.25)
    return seen_header


def _open_exclusive(output):
    return open(
        output,
        "xb",
        opener=lambda name, flags: os.open(name, flags, 0o600),
    )


def _positive_seconds(text):
    try:
        value = float(text)
    except ValueError as exc:
        raise argparse.ArgumentTypeError("duration must be a number of seconds") from exc
    if not math.isfinite(value) or value <= 0.0:
        raise argparse.ArgumentTypeError("duration must be a positive finite number")
    return value


def capture(output, command, duration=None, grace=_SHUTDOWN_GRACE_SECONDS):
    # A private socketpair has no filesystem name and cannot accept other clients.
    reader, writer = socket.socketpair(socket.AF_UNIX, socket.SOCK_DGRAM)
    child = None
    seen_header = False
    stop_signal = None
    duration_triggered = False
    escalated_kill = False
    kill_deadline = None
    duration_deadline = monotonic() + duration if duration is not None else None

    def _on_signal(signum, _frame):
        nonlocal stop_signal
        if stop_signal is None:
            stop_signal = signum

    prev_int = signal.getsignal(signal.SIGINT)
    prev_term = signal.getsignal(signal.SIGTERM)
    try:
        with reader, writer:
            reader.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1024 * 1024)
            writer.setsockopt(socket.SOL_SOCKET, socket.SO_SNDBUF, 1024 * 1024)
            fd = writer.fileno()
            env = os.environ | {"OPTICS_TRACE_PACE": "1", "OPTICS_TRACE_PACE_FD": str(fd)}

            try:
                stream = _open_exclusive(output)
            except FileExistsError:
                print(f"Output file already exists: {output}", file=sys.stderr)
                return 1
            except OSError as exc:
                print(f"Cannot create output file {output}: {exc}", file=sys.stderr)
                return 1

            with stream:
                signal.signal(signal.SIGINT, _on_signal)
                signal.signal(signal.SIGTERM, _on_signal)
                try:
                    child = subprocess.Popen(command, env=env, pass_fds=(fd,))
                except OSError as exc:
                    stream.close()
                    try:
                        os.unlink(output)
                    except OSError:
                        pass
                    print(f"Failed to launch {command[0]}: {exc}", file=sys.stderr)
                    if exc.errno == errno.ENOENT:
                        return 127
                    if exc.errno in (errno.EACCES, errno.EPERM):
                        return 126
                    return 1

                writer.close()
                reader.settimeout(0.25)

                while True:
                    now = monotonic()
                    if kill_deadline is None and (
                        stop_signal is not None
                        or (duration_deadline is not None and now >= duration_deadline)
                    ):
                        if stop_signal is None:
                            duration_triggered = True
                        if child.poll() is None:
                            child.terminate()
                        kill_deadline = now + grace
                    elif kill_deadline is not None and now >= kill_deadline:
                        if child.poll() is None:
                            escalated_kill = True
                            child.kill()
                            child.wait()
                        seen_header |= _drain_nonblocking(reader, stream)
                        stream.flush()
                        break

                    next_deadline = kill_deadline if kill_deadline is not None else duration_deadline
                    if next_deadline is not None:
                        reader.settimeout(min(0.25, max(0.01, next_deadline - now)))
                    else:
                        reader.settimeout(0.25)

                    try:
                        message = reader.recv(4096)
                    except TimeoutError:
                        stream.flush()
                        if child.poll() is not None:
                            # Its final datagram can race the timeout and poll.
                            seen_header |= _drain_nonblocking(reader, stream)
                            stream.flush()
                            break
                        continue
                    except InterruptedError:
                        continue

                    if message:
                        seen_header |= message.startswith(_HEADER_PREFIX)
                        stream.write(message)
    finally:
        signal.signal(signal.SIGINT, prev_int)
        signal.signal(signal.SIGTERM, prev_term)
        if child is not None and child.poll() is None:
            child.terminate()
            try:
                child.wait(timeout=grace)
            except subprocess.TimeoutExpired:
                child.kill()
                child.wait()

    if child is None:
        return 1
    status = child.returncode if child.returncode >= 0 else 128 - child.returncode
    if not seen_header:
        print("The application did not send an Optics pacing header.", file=sys.stderr)
        return status or 1
    if (
        duration_triggered
        and stop_signal is None
        and not escalated_kill
        and child.returncode in (0, -signal.SIGTERM)
    ):
        return 0
    return status


def _self_test():
    from unittest.mock import patch

    def bounded_child(output, program):
        # Arm the test clock once the fixture has installed its signal
        # disposition and sent the pacing header. A slow interpreter startup
        # must not turn a graceful exit or SIGKILL into an early SIGTERM.
        # The real startup bound also catches a child that never reports.
        start = time.monotonic()

        def fixture_clock():
            now = time.monotonic()
            if now - start < 5 and not (output.exists() and output.stat().st_size):
                return start
            return now

        with patch(__name__ + ".monotonic", fixture_clock):
            return capture(output, [py, "-B", "-c", program], duration=0.1, grace=0.5)

    script = Path(__file__).resolve()
    py = sys.executable

    with tempfile.TemporaryDirectory() as raw_td:
        td = Path(raw_td)

        # 1. Missing binary: exit 127 and leave no orphan output file.
        missing = td / "missing.live"
        rc = capture(missing, ["/nonexistent/optics_missing_binary"])
        assert rc == 127, f"expected 127 for missing binary, got {rc}"
        assert not missing.exists(), "orphan output file left behind on Popen failure"

        # 2. Existing output path: rejected without clobbering.
        existing = td / "existing.live"
        existing.write_bytes(b"preserve")
        rc = capture(existing, [py, "-B", "-c", "pass"])
        assert rc == 1, f"expected 1 for existing output, got {rc}"
        assert existing.read_bytes() == b"preserve"

        # 3. Missing pacing header: fails non-zero even when child exits 0.
        no_hdr = td / "no_header.live"
        rc = capture(no_hdr, [py, "-B", "-c", "pass"])
        assert rc == 1, f"expected 1 when no pacing header sent, got {rc}"

        # 4. --duration stopping a default-SIGTERM child (like an Optics GUI app):
        #    exits 0 after capturing the header and samples.
        default_term_child = (
            "import os, socket, time\n"
            "s = socket.fromfd(int(os.environ['OPTICS_TRACE_PACE_FD']), "
            "socket.AF_UNIX, socket.SOCK_DGRAM)\n"
            "s.send(b'# optics Wayland pacing v1 presentation_clock_id=1\\n')\n"
            "s.send(b'main time_ns=1 pulse=1 acquire begin=1 ordinal=1\\n')\n"
            "while True: time.sleep(0.05)\n"
        )
        dur_default = td / "dur_default.live"
        rc = bounded_child(dur_default, default_term_child)
        assert rc == 0, f"expected 0 on clean bounded capture, got {rc}"
        text = dur_default.read_text()
        assert "# optics Wayland pacing v1" in text and "ordinal=1" in text

        # 5. --duration stopping a child that traps SIGTERM and flushes a final sample.
        graceful_child = (
            "import os, signal, socket, sys, time\n"
            "s = socket.fromfd(int(os.environ['OPTICS_TRACE_PACE_FD']), "
            "socket.AF_UNIX, socket.SOCK_DGRAM)\n"
            "stop = False\n"
            "def h(_sig, _f): global stop; stop = True\n"
            "signal.signal(signal.SIGTERM, h)\n"
            "s.send(b'# optics Wayland pacing v1 presentation_clock_id=1\\n')\n"
            "s.send(b'main time_ns=1 pulse=1 acquire begin=1 ordinal=1\\n')\n"
            "while not stop: time.sleep(0.01)\n"
            "s.send(b'main time_ns=2 pulse=1 acquire begin=1 ordinal=2\\n')\n"
            "sys.exit(0)\n"
        )
        dur_graceful = td / "dur_graceful.live"
        rc = bounded_child(dur_graceful, graceful_child)
        assert rc == 0, f"expected 0 on graceful bounded capture, got {rc}"
        text = dur_graceful.read_text()
        assert "ordinal=1" in text and "ordinal=2" in text

        # 6. --duration against a child that ignores SIGTERM: escalates to SIGKILL
        #    and reports non-zero (137) so hung shutdowns are never masked.
        hung_child = (
            "import os, signal, socket, time\n"
            "signal.signal(signal.SIGTERM, signal.SIG_IGN)\n"
            "s = socket.fromfd(int(os.environ['OPTICS_TRACE_PACE_FD']), "
            "socket.AF_UNIX, socket.SOCK_DGRAM)\n"
            "s.send(b'# optics Wayland pacing v1 presentation_clock_id=1\\n')\n"
            "while True: time.sleep(0.05)\n"
        )
        dur_hung = td / "dur_hung.live"
        rc = bounded_child(dur_hung, hung_child)
        assert rc == 137, f"expected 137 when child hung past grace, got {rc}"

        # 7. External SIGTERM delivered to the collector CLI forwards termination
        #    and drains final datagrams before exiting.
        sig_out = td / "sig.live"
        proc = subprocess.Popen(
            [py, "-B", str(script), str(sig_out), "--", py, "-B", "-c", graceful_child],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            start_new_session=True,
        )
        try:
            # Both signal handlers are installed before the first sample.
            deadline = time.monotonic() + 8.0
            while time.monotonic() < deadline:
                if proc.poll() is not None:
                    raise AssertionError(f"collector exited during startup: {proc.returncode}")
                if sig_out.exists() and b"ordinal=1" in sig_out.read_bytes():
                    break
                time.sleep(0.02)
            else:
                raise AssertionError("collector did not capture the first sample within 8s")
            proc.send_signal(signal.SIGTERM)
            _, err = proc.communicate(timeout=5)
        except BaseException:
            # The fixture inherits the collector's pipes and can outlive it.
            try:
                os.killpg(proc.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
            proc.communicate(timeout=2)
            raise
        assert proc.returncode == 0, f"expected 0 on SIGTERM graceful exit, got {proc.returncode}: {err}"
        text = sig_out.read_text()
        assert "# optics Wayland pacing v1" in text and "ordinal=2" in text

        # 8. Invalid --duration arguments rejected by CLI parser.
        for bad in ("0", "-1", "nan", "inf", "abc"):
            res = subprocess.run(
                [py, "-B", str(script), "--duration", bad, str(td / "bad.live"), "--", "true"],
                capture_output=True,
                text=True,
            )
            assert res.returncode == 2, f"expected argparse error for --duration {bad}, got {res.returncode}"

    print("wayland pace collector self-test ok: 8 cases")
    return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--self-test",
        action="store_true",
        help="run built-in self-tests for collector lifecycle, signals, and duration handling",
    )
    parser.add_argument(
        "--duration",
        type=_positive_seconds,
        default=None,
        help="stop the application after this many seconds while draining final trace datagrams",
    )
    parser.add_argument("output", nargs="?", type=Path, help="new file for the live trace")
    parser.add_argument("command", nargs=argparse.REMAINDER, help="application and arguments")
    args = parser.parse_args()
    if args.self_test:
        return _self_test()
    if args.output is None:
        parser.error("provide an output path")
    command = args.command[1:] if args.command[:1] == ["--"] else args.command
    if not command:
        parser.error("provide an application to run")
    return capture(args.output, command, duration=args.duration)


if __name__ == "__main__":
    try:
        sys.exit(main())
    except KeyboardInterrupt:
        sys.exit(130)
