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


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--duration",
        type=_positive_seconds,
        default=None,
        help="stop the application after this many seconds while draining final trace datagrams",
    )
    parser.add_argument("output", nargs="?", type=Path, help="new file for the live trace")
    parser.add_argument("command", nargs=argparse.REMAINDER, help="application and arguments")
    args = parser.parse_args()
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
