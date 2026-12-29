#!/usr/bin/env python3
"""run_to_its_end.py - run a program into a log, and stop it when it says its end and does not end.

  run_to_its_end.py LOG SECONDS CMD [ARG...]

CMD's stdout and stderr go to this process's stdout and to LOG, line by line
and without the CR of a Windows program's line ends. The line `exit: reason=`
starts the limit: a program still there SECONDS later is stopped, TERM first,
and LOG gets the line `[psx-oracle] stopped: ...`. A program that has not said
its end is given all the time it takes. CMD leads a process group of its own,
and a stop takes the whole group, so a wrapper leaves no program behind.

Exit: CMD's own code, 128 + N for signal N, 124 when it was stopped."""
import os
import re
import signal
import subprocess
import sys
import threading

STOPPED = 124
END = re.compile(rb"\bexit: reason=")


def main():
    """Run the command and return its exit code."""
    if len(sys.argv) < 4 or not sys.argv[2].isdigit():
        print("usage: run_to_its_end.py LOG SECONDS CMD [ARG...]", file=sys.stderr)
        return 2
    path, limit, command = sys.argv[1], int(sys.argv[2]), sys.argv[3:]
    run = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, start_new_session=True)
    late = threading.Event()

    def stop():
        """End the program, by force when it does not go."""
        late.set()
        for how, wait in ((signal.SIGTERM, 10), (signal.SIGKILL, None)):
            try:
                os.killpg(run.pid, how)
                run.wait(wait)
            except (ProcessLookupError, subprocess.TimeoutExpired):
                pass

    timer = threading.Timer(limit, stop)
    timer.daemon = True
    armed = False
    with open(path, "wb", buffering=0) as log:
        def put(data):
            """Write DATA to both."""
            sys.stdout.buffer.write(data)
            sys.stdout.buffer.flush()
            log.write(data)

        for line in run.stdout:
            put(line.replace(b"\r", b""))
            if not armed and END.search(line):
                armed = True
                timer.start()
        code = run.wait()
        timer.cancel()
        if late.is_set():
            put(f"\n[psx-oracle] stopped: the run said its end and had not ended {limit} s later\n".encode())
            return STOPPED
    return code if code >= 0 else 128 - code


if __name__ == "__main__":
    sys.exit(main())
