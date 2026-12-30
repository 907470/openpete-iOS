#!/usr/bin/env python3
"""soak_session.py - what a recorded play session is made of, from its row of games/GAME/bk2/soak/sessions.txt.

  soak_session.py card GAME NAME OUT            the memory card the session boots from
  soak_session.py recipe GAME NAME OUT [DIR]    the recipe of scripts/capture_golden.sh and
                                                tests/harness/check_psx_oracle.sh, with the recording in DIR
  soak_session.py again GAME NAME               record the session anew in a scratch folder, from the movie and
                                                a card made for it, and compare every file with the recording

The card is the one scripts/make_s2_progress_card.py or make_s3_level_card.py
writes for the row's level (both read the level's number from the built
executable, Spyro 2's also plays the movie that makes the save), with the foreign
saves the row asks for put on it by tests/harness/make_full_card.py.

A session is recorded for the first time by
  python3 scripts/soak_session.py recipe GAME NAME /tmp/session.conf
  scripts/capture_golden.sh --game GAME --recipe /tmp/session.conf

OPENPETE_BIN names the executable (default build/linux-release/openpete).
Exit: 0; `again`: 0 every file the same, 2 a file differs or is missing, 64
the recording, the recorder or an input is missing; else 1."""
import os
import subprocess
import sys
import tempfile
from collections import namedtuple
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts/lib"))
import hostenv  # noqa: E402  (the path is set above)

GAMES = ("spyro-2", "spyro-3")
Session = namedtuple("Session", "name level seed records foreign moved ends")


def sessions(game):
    """Return the sessions of GAME by name, in the list's order; raise ValueError on a row that is not one."""
    rows = {}
    for line in (ROOT / f"games/{game}/bk2/soak/sessions.txt").read_text(encoding="ascii").splitlines():
        if line.startswith("#"):
            continue
        part = line.split()
        if len(part) != len(Session._fields) or not part[3].isdigit() or part[0] in rows:
            raise ValueError(f"{game}: no session's row, or a name twice: {line!r}")
        rows[part[0]] = Session(*part[:3], int(part[3]), *part[4:])
    return rows


def ends(session):
    """Return how many records of SESSION are compared: all, or those before the disc read that is open at the recording's end."""
    return session.records if session.ends == "-" else int(session.ends)


def card(game, session, out):
    """Write the card SESSION boots from to OUT."""
    exe = os.environ.get("OPENPETE_BIN", str(ROOT / "build/linux-release/openpete"))
    maker = "make_s2_progress_card.py" if game == "spyro-2" else "make_s3_level_card.py"
    hostenv.sandbox()   # both makers start the executable
    out = Path(out).absolute()
    out.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as scratch:
        made = Path(scratch) / "card.mcd"
        run([sys.executable, f"scripts/{maker}", "--bin", exe, "--level", session.level, "--out", made])
        if session.foreign != "-":
            run([sys.executable, "tests/harness/make_full_card.py", made, made, "beside", *session.foreign.split(",")])
        out.write_bytes(made.read_bytes())


def run(command):
    """Run COMMAND in the checkout; its output is shown when it fails, which ends this program."""
    done = subprocess.run([str(c) for c in command], cwd=ROOT, capture_output=True, text=True, check=False)
    if done.returncode:
        sys.exit(f"soak_session: {command[1]} ended with {done.returncode}\n{done.stdout}{done.stderr}")


def recipe(game, session, out, folder=""):
    """Write the recipe of SESSION to OUT, its recording in FOLDER, by default the recorder's own."""
    Path(out).write_text(f'source games/{game}/reference-ares/oracle.conf\nsource scripts/lib/ares_rows.sh\n'
                         f'op_ares_session {game} {session.name} {session.records} "{folder}"\n', encoding="utf-8")


def again(game, session):
    """Record SESSION anew and return the exit code of the comparison with its recording."""
    said = f"[soak-session] {game} {session.name}"
    with tempfile.TemporaryDirectory(prefix="soak-session.") as scratch:
        conf = Path(scratch) / "recipe.conf"
        recipe(game, session, conf)
        held = Path(subprocess.run(["bash", "-c", 'source "$1" && printf %s "$GOLDEN"', "_", conf], cwd=ROOT, capture_output=True, text=True, check=True).stdout)
        if not (ROOT / held).exists():
            print(f"{said}: SKIP: no recording at {held}")
            return 64
        recipe(game, session, conf, f"{scratch}/new")
        code = subprocess.run(["scripts/capture_golden.sh", "--game", game, "--recipe", conf], cwd=ROOT, check=False).returncode
        if code:
            print(f"{said}: {'SKIP: it cannot be recorded here' if code == 64 else 'verdict=FAIL: the capture failed'}")
            return 64 if code == 64 else 2
        # The manifest names the folder of its inputs; it holds the digests of the files compared here.
        old, new = ({p.name: p for p in folder.glob(f"{held.name}*") if p.suffix != ".json"} for folder in ((ROOT / held).parent, Path(scratch) / "new"))
        differ = sorted(n for n in old.keys() | new.keys() if n not in old or n not in new or old[n].read_bytes() != new[n].read_bytes())
        print(f"{said}: files={len(old)}/{len(new)} records={session.records} "
              + (f"verdict=FAIL: {' '.join(differ)}" if differ else "verdict=PASS"))
        return 2 if differ else 0


def main(argv):
    """Do what the arguments ask and return the exit code."""
    if len(argv) not in (3, 4, 5) or argv[0] not in ("card", "recipe", "again") or argv[1] not in GAMES or (len(argv) == 3) != (argv[0] == "again"):
        print(__doc__, file=sys.stderr)
        return 1
    known = sessions(argv[1])
    if argv[2] not in known:
        print(f"soak_session: {argv[1]} has no session {argv[2]}", file=sys.stderr)
        return 1
    if argv[0] == "again":
        return again(argv[1], known[argv[2]])
    {"card": card, "recipe": recipe}[argv[0]](argv[1], known[argv[2]], *argv[3:])
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
