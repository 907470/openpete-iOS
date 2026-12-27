"""Fence: a scripted headless launch takes its share of the machine's memory.

A game on the software renderer holds 1 to 4 GiB, and the harnesses, corpus
captures and containers of a machine run side by side. Each scripted launch
therefore takes a claim (scripts/lib/mem_claim.sh) and waits while the claims
held leave no room for it. A launch without one still runs and still passes;
it takes memory the others were promised, and what the kernel then kills is
any of them.

The rule is scripts/lib/mem_claim.sh's own (op_mem_game): a command naming
--headless, --disc, --ingest or --bug-report-replay starts a game that uses
this machine's memory, unless it runs a Windows exe.

Shell files are judged command by command, so a bare launch beside claimed
ones is found. A launch is a command that runs the game binary by path, or a
variable, and names one of the four flags itself or in a variable it expands.
The script's or function's own "$@" counts as naming one behind a binary the
file names or behind scripts/lib/game.sh's PG_BIN. It is claimed by op_own_run, op_mem_run, pg_capture or
mem_claim.sh in front of it, by standing between an op_mem_claim and the next
op_mem_release (the end of the file without one), or by standing in a function the file hands to cj_run (scripts/corpus-jobs.sh),
which claims for each job.

Python files are judged whole: a file that starts a process and holds one of
the four flags in a list or tuple literal, and that sandbox_guard reads as a
launcher, calls hostenv.mem_claim, runs mem_claim.sh, or starts its games
through check_launcher.py's run_session.

Not launches here: a Windows exe (a variable counts as one when every value
the file gives it is one and no caller can replace it; a file that says `xvfb-guard: windows-only` runs
no other), the reference emulator (--bios), and a listing (--skip-to-level
or --skip-to-cutscene without a name or with one ending in _list, which no
level has), which prints the table and exits before the game starts.

What the fence cannot see: whether the op_mem_claim above a launch ran before
it, whether a Python launcher that calls mem_claim does so for each launch, a
command assembled in a string for `bash -c`, and a game handed as an
argument to a function or another program that then starts it.

Escape: `mem-claim-guard: intentional <reason>` for a launch that must not
claim or that runs under a claim its caller took, the reason written after
the marker; `mem-claim-guard: no-launch`, or sandbox_guard's no-launch
marker, for a file that names the binary and never starts it.

This file names the binaries without launching anything, so:
sandbox-guard: no-launch, wslenv-guard: no-launch, rumble-guard: no-launch,
input-lock-guard: no-launch

Run: python3 scripts/fences/mem_claim_guard.py [root ...]
Exit: 0 clean, 65 a launcher takes no claim.
"""
import ast
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rumble_guard                                         # noqa: E402
import sandbox_guard                                        # noqa: E402

OPENPETE = sandbox_guard.OPENPETE

# op_mem_game's flags.
FLAGS = ("--headless", "--disc", "--ingest", "--bug-report-replay")
FLAG = re.compile(r"(?<![\w-])(?:%s)(?![\w-])" % "|".join(FLAGS))
CLAIM_WORD = re.compile(r"\b(?:op_own_run|op_mem_run|pg_capture)\b|\bmem_claim\.sh\b")
CLAIM_CALL = re.compile(r"(?:^|[;&|({]|\b(?:then|do|else)\b|\w=\S*)\s*op_mem_claim\s", re.M)
RELEASE = re.compile(r"\bop_mem_release\b")
CJ_RUN = re.compile(r"\bcj_run\s+(\w+)")
FUNCTION = re.compile(r"^(\s*)(?:function\s+)?(\w+)\s*\(\)\s*[{(]")
PY_CLAIM = re.compile(r"\bmem_claim\(|\bmem_claim\.sh\b")
PY_CLAIM_OR_SESSION = re.compile(PY_CLAIM.pattern + r"|\brun_session\(")
LISTING = re.compile(r"--skip-to-(?:level|cutscene)[\"']?\s*(?:$|\d?>|\w+_list\b)")
OWN_ARGS = re.compile(r"\$@|\$\*|\$\{@")
WINDOWS = re.compile(r"\.exe\b|\bwin_tree_exe\b")
EMULATOR = re.compile(r"(?<![\w-])--bios(?![\w-])")
# A variable holding one of these runs a script or another program, which
# claims for the games it starts.
OTHER_PROGRAM = re.compile(r"\.(?:sh|py|bash)\b|\bpython3?\b|\bbash\b")
GAME_SH_BINARY = "PG_BIN"
# The innermost parentheses of a line, with what marks them as an array's.
PARENS = re.compile(r"(=?)[$<>]?\(([^()]*)\)")
DUPLICATED_FD = re.compile(r"\d?[<>]&(?:\d|-|\$\w+)|&>")
SEPARATOR = re.compile(r"\|\||&&|[;&|()`]")
WORD = re.compile(r"""(?:"(?:\\.|[^"\\])*"|'[^']*'|[^\s"']|["'])+""")
# rumble_guard's assignment, also as the first word of a case arm.
ASSIGN = re.compile(rumble_guard.SH_ASSIGN.pattern.replace("[;&|(]", "[;&|()]"), re.X)
# A value the caller can replace.
DEFAULTED = re.compile(r"\$\{\w+:?-")
# A value ends with its word, unless it is an array's.
ARRAY_OPEN = re.compile(r"\b\w+\+?=\([^)]*$")
# Options of env, timeout and xvfb-run whose value is the next word.
TAKES_VALUE = ("-u", "-s")
# Words in front of the executed one: rumble_guard's prefixes, the shell's
# own keywords and a quoted assignment for `env`.
BEFORE = re.compile(rumble_guard.PREFIX_WORD.pattern + r"""|(?:if|while|until|[{])$
    |["']?[A-Za-z_]\w*=""", re.X)
ASSIGNED = re.compile(r"""["']?[A-Za-z_]\w*=""")

# A program that runs the command behind its own two arguments, as timeout does.
RUNS_THE_REST = re.compile(r"\bpython3\s+\S*run_to_its_end\.py\s+(?:%s)\s+(?:%s)\s+" % (WORD.pattern, WORD.pattern))

EXEMPT = re.compile(r"mem-claim-guard:\s*(?:intentional[\s#:(-]*\w+(?:[\s#]+[\w']+)+|no-launch)"
                    r"|sandbox-guard:\s*no-launch|xvfb-guard:\s*windows-only")


def holders(assigns, pattern):
    """Names of the variables whose value matches pattern, directly or
    through another such variable."""
    found = set()
    changed = True
    while changed:
        changed = False
        for var, val in assigns:
            if var not in found and (pattern.search(val) or expands(val, found)):
                found.add(var)
                changed = True
    return found


def expands(text, names):
    """True when text expands one of the named variables."""
    return any(rumble_guard.var_ref(n).search(text) for n in names)


def windows_only(assigns):
    """Names of the variables whose every non-empty value is a Windows exe,
    by name or through another such variable."""
    values = {}
    for var, val in assigns:
        if val.strip("\"' "):
            values.setdefault(var, []).append(val)
    found = set()
    changed = True
    while changed:
        changed = False
        for var, vals in values.items():
            if var not in found and all(
                    not DEFAULTED.match(v.strip('"')) and (WINDOWS.search(v) or expands(v, found)) for v in vals):
                found.add(var)
                changed = True
    return found


def job_lines(lines):
    """The numbers of the lines inside functions that cj_run runs. A function ends at the
    first closing brace or parenthesis indented as its name is."""
    jobs = {m.group(1) for line in lines for m in CJ_RUN.finditer(line)}
    inside, end = set(), None
    for n, line in enumerate(lines):
        m = FUNCTION.match(line)
        if end is None and m and m.group(2) in jobs:
            end = re.compile(re.escape(m.group(1)) + r"[})]")
        if end is not None:
            inside.add(n)
            if end.match(line):
                end = None
    return inside


def commands(line):
    """The simple commands of a logical line: those inside command and
    process substitutions and subshells first, each replaced by a stand-in
    variable in the command around it. An array's words are no command."""
    line = RUNS_THE_REST.sub("", DUPLICATED_FD.sub(" ", line))
    while True:
        m = PARENS.search(line)
        if m is None:
            break
        if not m.group(1):
            yield from SEPARATOR.split(m.group(2))
        line = line[:m.start()] + (m.group(1) or "$") + "INNER" + line[m.end():]
    yield from SEPARATOR.split(line)


def join_arrays(lines):
    """Logical lines with each array's elements on the line that opens it."""
    out, inside = [], False
    for line in lines:
        if inside:
            out[-1] += " " + line.strip()
            inside = ")" not in line
        else:
            out.append(line)
            inside = ARRAY_OPEN.search(line) is not None
    return out


def flat(line):
    """A line with each command substitution written as one word, its text
    kept."""
    while True:
        m = PARENS.search(line)
        if m is None or m.group(1):
            return line
        line = line[:m.start()] + "$<" + re.sub(r"[\s\"';&|]", "~", m.group(2)) + ">" + line[m.end():]


def claimed_lines(lines):
    """The numbers of the lines between an op_mem_claim and the next
    op_mem_release, or the end of the file."""
    inside, held = set(), False
    for n, line in enumerate(lines):
        held = held or CLAIM_CALL.search(line) is not None
        if held:
            inside.add(n)
            held = RELEASE.search(line) is None
    return inside


def assignments(lines):
    """[(variable, value)] of every shell assignment, one in front of a
    command included; the value is one word or a whole array."""
    out = []
    for line in map(flat, lines):
        for m in ASSIGN.finditer(line):
            val = m.group(3)
            if not val.startswith("("):
                word = WORD.match(val)
                val = word.group() if word else ""
            out.append((m.group(1), val))
    return out


def program(value):
    """The word an assigned value executes when it is run: its first one
    that is no prefix, or its last when all are."""
    words = WORD.findall(value.lstrip("("))
    return next((w for w in words if not BEFORE.match(w)), words[-1] if words else "")


def executed(command):
    """The words a command may execute when it runs the game binary by path
    or a variable: those up to its first long option that are one, wrappers
    and assignments apart. Empty when a plain word (a program, a function, a
    builtin) comes first."""
    found, skip = [], False
    for w in WORD.findall(command):
        if skip:
            skip = False
        elif w in TAKES_VALUE:
            skip = True
        elif w.startswith("--"):
            break
        elif "$" in w and not ASSIGNED.match(w) or rumble_guard.LAUNCH.search(w):
            found.append(w)
        elif not (BEFORE.match(w) or CLAIM_WORD.search(w)):
            break
    return " ".join(found)


def shell_bare(code):
    """The launches of shell code that take no claim, as source lines."""
    lines = join_arrays(rumble_guard.logical_lines(code))
    assigns = assignments(lines)
    binary = holders(assigns, rumble_guard.LAUNCH) | {GAME_SH_BINARY}
    flagged = holders(assigns, FLAG)
    programs = [(var, program(val)) for var, val in assigns]
    skipped = holders(programs, CLAIM_WORD) | holders(programs, OTHER_PROGRAM) | windows_only(assigns)
    covered = job_lines(lines) | claimed_lines(lines)

    def bare(command):
        """True when one command is a launch without a claim."""
        run = executed(command)
        names_game = FLAG.search(command) or expands(command, flagged) or (
            OWN_ARGS.search(command) and (rumble_guard.LAUNCH.search(run) or expands(run, binary)))
        return bool(run and names_game) and not (
            CLAIM_WORD.search(command) or WINDOWS.search(run) or expands(run, skipped)
            or LISTING.search(command) or EMULATOR.search(command))

    return [" ".join(line.split()) for n, line in enumerate(lines)
            if n not in covered and any(bare(c) for c in commands(line))]


def py_bare(name, text, code):
    """True when Python source starts a game and never claims."""
    claims = PY_CLAIM if "def run_session(" in code else PY_CLAIM_OR_SESSION
    if claims.search(code) or not sandbox_guard.launches(name, text):
        return False
    try:
        tree = ast.parse(text)
    except (SyntaxError, ValueError):
        return False
    spawn = flag = False
    for node in ast.walk(tree):
        if isinstance(node, ast.Call):
            called = getattr(node.func, "attr", getattr(node.func, "id", ""))
            spawn = spawn or called in sandbox_guard.SPAWN_CALLS
        elif isinstance(node, (ast.List, ast.Tuple)):
            flag = flag or any(isinstance(e, ast.Constant) and e.value in FLAGS for e in node.elts)
    return spawn and flag


def offends(name, text):
    """The launches of one file that take no claim: source lines in shell,
    one summary line in Python; empty when the file is clean."""
    if EXEMPT.search(text):
        return []
    code = rumble_guard.code_text(name, text)
    if name.endswith(".py"):
        return ["starts the game and never calls hostenv.mem_claim"] if py_bare(name, text, code) else []
    return shell_bare(code)


def scan(root):
    """[(path relative to root, bare launches)] for the scripts under root."""
    bad = []
    for dirpath, dirnames, filenames in os.walk(root):
        dirnames[:] = sorted(d for d in dirnames if d not in rumble_guard.SKIP_DIRS)
        for name in sorted(filenames):
            if not name.endswith(rumble_guard.SUFFIXES):
                continue
            path = os.path.join(dirpath, name)
            try:
                with open(path, "r", encoding="utf-8", errors="replace") as fh:
                    text = fh.read()
            except OSError:
                continue
            found = offends(name, text)
            if found:
                bad.append((os.path.relpath(path, root), found))
    return bad


def main():
    """Scan the roots, print each bare launch, exit 65 when there is one."""
    roots = [os.path.abspath(r) for r in sys.argv[1:]] or [OPENPETE]
    bad = [(os.path.join(root, p) if len(roots) > 1 else p, found)
           for root in roots for p, found in scan(root)]
    if not bad:
        print("fence (mem_claim_guard): clean")
        return 0
    sys.stderr.write("FENCE (mem_claim_guard): these launches take no claim on the machine's "
                     "memory, so they start beside games that already hold it:\n")
    for path, found in bad:
        sys.stderr.write(f"  {path}\n")
        for line in found:
            sys.stderr.write(f"      {line[:150]}\n")
    sys.stderr.write(
        "\nFix: `op_mem_run` in front of the launch (scripts/lib/sandbox.sh brings it), or "
        "`op_own_run` (own_children.sh); `op_mem_claim MIB` and `op_mem_release` around games "
        "that need each other; `with hostenv.mem_claim(cmd, env):` in Python. A launch that "
        "must not claim adds `mem-claim-guard: intentional <reason>`; a file that never starts "
        "the game adds `mem-claim-guard: no-launch`.\n")
    return 65


if __name__ == "__main__":
    sys.exit(main())
