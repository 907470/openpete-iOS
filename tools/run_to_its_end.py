#!/usr/bin/env python3
"""run_to_its_end.py - run a program into a log, and stop it when it says its end and does not end.

  run_to_its_end.py LOG SECONDS CMD [ARG...]

CMD's stdout and stderr go to this process's stdout and to LOG, line by line
and without the CR of a Windows program's line ends. The line `exit: reason=`
starts the limit: a program still there SECONDS later is stopped, and LOG gets
the line `[psx-oracle] stopped: ...`. A program that has not said its end is
given all the time it takes.

CMD leads a process group of its own, and what stops it stops the group: the
limit, a TERM, INT or HUP to this process, the loss of this process's stdout,
or an error here. The group gets the signal (TERM for all but a signal) and ten
seconds, then KILL. This process stays until nobody is left in the group, and
ends one second after the KILL whatever still holds it: a child that left the
group with the pipe, a reader of its output that stands still. A
signal that was ignored when this process started (nohup) stays ignored by both.

Before those lines LOG says how long the threads of CMD ran and how long they
waited for a core (Linux), in the last line of every run that was not stopped:
whether a run against the wall clock had the cores to decide anything.

Exit: 124 when the limit stopped CMD, 128 + N when signal N to this process or,
as TERM, the loss of its stdout did, whatever CMD answers: a program that takes
the signal and ends in good order says 0. LOG says so in a line of its own, not
the limit's, which the gate answers with a second try. Else CMD's own code, 128
+ N when signal N ended it."""
import os
import re
import signal
import subprocess
import sys
import threading
import time

STOPPED = 124
GRACE = 10
END = re.compile(rb"\bexit: reason=")
SIGNALS = (signal.SIGTERM, signal.SIGINT, signal.SIGHUP)


class Waiting(threading.Thread):
    """How long the threads of a command ran, and how long they stood ready without a core (Linux), looked up every LOOK seconds while it runs."""

    LOOK, PROC = 1.0, "/proc"

    def __init__(self, session):
        """Watch the processes of SESSION, the command's own and all it starts."""
        super().__init__(daemon=True)
        self.session, self.began, self.done, self.seen = str(session), time.monotonic(), threading.Event(), {}

    def threads(self):
        """Yield the folder of every thread there is now of the session's processes."""
        for pid in filter(str.isdigit, os.listdir(self.PROC)):
            try:
                with open(f"{self.PROC}/{pid}/stat", encoding="utf-8", errors="replace") as f:
                    if f.read().rsplit(")", 1)[1].split()[3] == self.session:
                        yield from (f"{self.PROC}/{pid}/task/{thread}" for thread in os.listdir(f"{self.PROC}/{pid}/task"))
            except (OSError, IndexError):   # it has just ended
                continue

    def look(self):
        """Note the nanoseconds every thread ran and waited; one that has ended keeps what it had."""
        for thread in self.threads():
            try:
                with open(f"{thread}/schedstat", encoding="ascii") as f:
                    self.seen[thread] = tuple(map(int, f.read().split()[:2]))
            except (OSError, ValueError):   # it has just ended, or the system does not say
                continue

    def run(self):
        """Look until line() is asked for."""
        while os.path.isdir(self.PROC) and not self.done.wait(self.LOOK):
            self.look()

    def line(self):
        """Return the log's last line once the command has ended; there is one for every run, so that the command cannot have written it."""
        self.done.set()
        self.join()
        ran, waited = (sum(times[n] for times in self.seen.values()) / 1e9 for n in (0, 1))
        said = f"the run's threads ran {ran:.1f} s and waited {waited:.1f} s for a core" if ran >= 0.1 else "nothing was seen of the run's threads"
        return f"\n[psx-oracle] cores: {said}, over {time.monotonic() - self.began:.0f} s\n".encode()


class Group:
    """The process group a command leads."""

    def __init__(self, command, give_up):
        """Start COMMAND. SIGNALS are held back until take_signals(), so none comes while nobody would pass it on. GIVE_UP ends this process."""
        before = signal.pthread_sigmask(signal.SIG_BLOCK, SIGNALS)
        self.leader = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, start_new_session=True,
                                       preexec_fn=lambda: signal.pthread_sigmask(signal.SIG_SETMASK, before))
        self.before, self.give_up, self.stopped = before, give_up, 0

    def take_signals(self):
        """Pass SIGNALS on to the group from now on, those held back since the start first."""
        for number in SIGNALS:
            if signal.getsignal(number) != signal.SIG_IGN:
                signal.signal(number, lambda got, _: self.stop(got))
        signal.pthread_sigmask(signal.SIG_SETMASK, self.before)

    def send(self, number):
        """Send the group signal NUMBER, 0 to ask only, and return whether anybody was there."""
        try:
            os.killpg(self.leader.pid, number)
        except ProcessLookupError:
            return False
        return True

    def stop(self, number, code=0):
        """Send the group NUMBER and, GRACE seconds after the first such call, KILL; the first call's CODE, or 128 + NUMBER, is the run's."""
        first = not self.stopped
        if first:
            self.stopped = code or 128 + number   # before the signal: the program may end by it at once
        self.send(number)
        if first:
            force = threading.Timer(GRACE, self.force)
            force.daemon = True
            force.start()

    def force(self):
        """KILL the group and, when this process has not ended by itself one second later, end it."""
        self.send(signal.SIGKILL)
        time.sleep(1)
        self.give_up()

    def ended(self):
        """Wait for the leader and, when the group was stopped, for everybody else in it; return the leader's code."""
        code = self.leader.wait()
        while self.stopped and self.send(0):
            time.sleep(0.05)
        return code if code >= 0 else 128 - code


def main():
    """Run the command and return its exit code."""
    if len(sys.argv) < 4 or not sys.argv[2].isdigit():
        print("usage: run_to_its_end.py LOG SECONDS CMD [ARG...]", file=sys.stderr)
        return 2
    path, limit, command = sys.argv[1], int(sys.argv[2]), sys.argv[3:]
    with open(path, "wb", buffering=0) as log:
        last = threading.Lock()   # who writes the last line; held to the end by the one that does

        def why():
            """Return the line that says what stopped the run."""
            if group.stopped == STOPPED:
                return f"\n[psx-oracle] stopped: the run said its end and had not ended {limit} s later\n".encode()
            return f"\n[psx-oracle] ended from outside: signal {group.stopped - 128}, or the output was closed\n".encode()

        def give_up():
            """End this process, its last line in the log."""
            try:
                if last.acquire(blocking=False):
                    log.write(why())
            finally:
                os._exit(group.stopped)

        def show(data):
            """Write DATA to stdout; return False once that is gone."""
            try:
                sys.stdout.buffer.write(data)
                sys.stdout.buffer.flush()
            except BrokenPipeError:
                return False
            return True

        group = Group(command, give_up)
        waiting = Waiting(group.leader.pid)
        timer = threading.Timer(limit, group.stop, (signal.SIGTERM, STOPPED))
        timer.daemon = True
        armed = lost = False
        try:
            group.take_signals()
            waiting.start()
            for line in group.leader.stdout:
                line = line.replace(b"\r", b"")
                log.write(line)
                if not lost and not show(line):
                    lost = True
                    group.stop(signal.SIGTERM)
                if not armed and END.search(line):
                    armed = True
                    timer.start()
        except BaseException:  # a log that takes no more, no stdout at all: nobody would read the program any longer
            group.stop(signal.SIGTERM)
            group.ended()
            raise
        code = group.ended()
        timer.cancel()
        log.write(waiting.line())
        if group.stopped:
            code = group.stopped
            last.acquire()
            log.write(why())
            lost = not show(why()) or lost
    if lost:
        os.dup2(os.open(os.devnull, os.O_WRONLY), sys.stdout.fileno())  # or the interpreter complains at its own end
    return code


if __name__ == "__main__":
    sys.exit(main())
