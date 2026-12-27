#!/usr/bin/env python3
"""Compare what the compiler makes of a commit that moves code between C files with what it made before.

usage: compare_objects.py MANIFEST [--before REV] [--after REV]

Compiles every C and C++ file the commit touches, as it stood before (default: the parent of --after) and as it
stands after (default HEAD), to assembly at -O0, under each preset and under clang with linux-release's flags. Two
tree ids do as well as two commits. Says EQUAL, or names what differs.

exit 0  equal under every configuration
     1  something differs
     3  something was not compiled: a preset without a compile database, a file no preset builds or that does not
        compile, or an old header whose code changed, since the files that read it are not looked for; the body of
        a macro that no C file of core/ and games/ names is not code

A file's flags are its own entry of the compile database (this checkout's build/, else the main checkout's), or the
entry of the manifest's source while it has none; core/ and games/ are read from the revision, all else from the
checkout of the database. Not seen, at -O0 with NDEBUG: comments, unused macros, conditional arms no configuration
takes, an assert, a change of CMakeLists.txt, and a constant's address that is another in each file.

Each symbol of the assembly is an atom: its section, flags, alignment, type, size and linkage, and its instructions or
bytes with each name in them a reference. The two sides are walked together from the names of the program, and each
reference is followed to the definition it reaches, so a name is compared by what it stands for:
  - labels, constants and the number behind a function's static are never compared by name;
  - an atom that can change (a writable section) stands for exactly one on the other side: a copy of it is a fault;
  - one that cannot change may stand in more files than before.
Linkage and name may change for the manifest's exports alone.
"""
import argparse
import json
import os
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
from collections import defaultdict, deque

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import c_text as ct  # noqa: E402
import move_code as mc  # noqa: E402

CLANG = next((c for c in ("clang-19", "clang-14", "clang") if shutil.which(c)), None)
CONFIGS = (("linux-release", None), ("linux-release", CLANG or "clang"), ("linux-release-launcher", None),
           ("windows-mingw", None), ("windows-mingw-launcher", None))
SOURCE, HEADER = (".c", ".cc", ".cpp"), (".h", ".hpp", ".inc")
# An undeclared function compiles in C with a guessed type; the database's own -Werror flags do not cover all of these.
STRICT = ["-Werror=implicit-function-declaration", "-Werror=implicit-int"]
SHOW = 25

DROP = re.compile(r"\.(cfi_\w+|file|ident|loc|addrsig\w*|seh_\w+|build_version|code64|att_syntax|loc_mark\w*)\b")
LABEL = re.compile(r'^([A-Za-z_.$][\w.$@?]*|"[^"]+"):\s*(.*)$')
SYM = re.compile(r'(?<![\w.%@"])([A-Za-z_.][\w.$]*)(@[\w@]+)?')
STR = re.compile(r'"(?:\\.|[^"\\])*"')
SUFFIX = re.compile(r"(_\d+)?\.\d+$")   # `name.12`; `name_345.12` has a __LINE__ pasted in
ZERO = {".byte 0": 1, ".short 0": 2, ".value 0": 2, ".long 0": 4, ".quad 0": 8}
CODE = re.compile(r"\.(text|init|fini)\b")
MACRO = re.compile(r"#\s*define\s+(\w+)")


class Atom:
    """One symbol, or one unnamed stretch of a section."""
    __slots__ = ("tu", "name", "section", "flags", "lines", "align", "meta", "refs", "text")

    def __init__(self, tu, name, section, flags):
        self.tu, self.name, self.section, self.flags = tu, name, section, flags
        self.lines, self.align, self.meta, self.refs, self.text = [], "", {}, [], []

    def code(self):
        """Return whether the atom is instructions."""
        return "x" in self.flags

    def writable(self):
        """Return whether the atom can change while the program runs."""
        return "w" in self.flags and not self.section.startswith(
            (".data.rel.ro", ".init_array", ".fini_array", ".ctors", ".dtors"))

    def __repr__(self):
        return f"{self.name or '(unnamed)'} [{self.tu} {self.section}]"


def flags_of(section, given):
    """Return the flags of a section, x and w alone."""
    if given is not None:
        return "".join(c for c in "wx" if c in given)
    if CODE.match(section):
        return "x"
    return "w" if section.startswith((".data", ".bss", ".tdata", ".tbss", ".sdata")) else ""


class Unit:
    """The atoms of one file's assembly."""

    def __init__(self, tu, text):
        self.tu, self.atoms, self.by, self.meta = tu, [], {}, defaultdict(dict)
        self.inner = {}                       # code label -> (atom, position)
        cur, secs, stack = {}, {}, []
        sec, pend = ".text", defaultdict(list)
        prev = sec

        def atom(name):
            a = Atom(tu, name, sec, secs.get(sec, flags_of(sec, None)))
            self.atoms.append(a)
            cur[sec] = a
            if name:
                self.by[name] = a
            return a
        for raw in text.split("\n"):
            ln = raw.strip()
            if not ln or ln.startswith(("#", "//")) or DROP.match(ln):
                continue
            m = LABEL.match(ln)
            if m and not ln.startswith('"'):
                n, ln = m.group(1), m.group(2)
                code = "x" in secs.get(sec, flags_of(sec, None))
                if n.startswith(".L") and code:
                    a = cur.get(sec) or atom("")
                    a.lines += pend.pop(sec, [])
                    a.lines.append(("label", n))
                    self.inner[n] = a
                else:
                    old = cur.get(sec)
                    a = atom(n)
                    a.align = " ".join(pend.pop(sec, []))
                    if old is not None and old.name and not old.lines and self.meta[old.name].get("size") is None:
                        old.lines.append(f"=next {n}")
                if not ln:
                    continue
            w = ln.split(None, 1)
            d, rest = w[0], w[1] if len(w) > 1 else ""
            args = [x.strip() for x in rest.split(",")]
            if d in (".text", ".data", ".bss"):
                prev, sec = sec, d
                if args[0]:
                    sec = d + args[0]
            elif d in (".section", ".pushsection"):
                if d == ".pushsection":
                    stack.append(sec)
                prev, sec = sec, args[0].strip('"')
                if len(args) > 1:
                    secs[sec] = flags_of(sec, args[1].strip('"'))
            elif d == ".popsection":
                sec = stack.pop()
            elif d == ".previous":
                prev, sec = sec, prev
            elif d in (".align", ".p2align", ".balign"):
                pend[sec].append(ln.replace("\t", " "))
            elif d in (".globl", ".global", ".local", ".weak", ".hidden", ".protected", ".internal"):
                for x in args:
                    self.meta[x][d.replace(".global", ".globl")] = True
            elif d == ".type":
                self.meta[args[0]]["type"] = args[1]
            elif d == ".size":
                self.meta[args[0]]["size"] = "" if "-" in args[1] else args[1]
            elif d == ".def":
                self.meta[args[0].split(";")[0].strip()].update(re.findall(r"\.(type)\s+(\d+)", ln))
            elif d in (".comm", ".lcomm"):
                keep, sec = sec, ".bss"
                a = atom(args[0])
                cur.pop(".bss")
                sec = keep
                a.lines, a.align = [f".zero {args[1]}"], f"{d} {args[2] if len(args) > 2 else ''}"
                self.meta[args[0]].update(comm=d)
                if d == ".comm" and self.meta[args[0]].get(".local"):        # ELF: what .type and .size say elsewhere
                    self.meta[args[0]].update(type="@object", size=args[1])
            elif d in (".set", ".equ"):
                a = Atom(tu, args[0], "(alias)", "")
                a.lines = [f"= {args[1]}"]
                self.atoms.append(a)
                self.by[args[0]] = a
            else:
                a = cur.get(sec) or atom("")
                a.lines += pend.pop(sec, [])
                a.lines.append(ln.replace("\t", " ").replace(".space ", ".zero "))
        self.finish()

    def finish(self):
        """Turn the lines of each atom into text with places for its references."""
        asked = set()
        for a in self.atoms:
            for ln in a.lines:
                if isinstance(ln, str):
                    asked |= {m.group(1) for m in SYM.finditer(STR.sub('""', ln)) if m.group(1).startswith(".L")}
        self.place = {}
        for a in self.atoms:
            k = 0
            for ln in a.lines:
                if not isinstance(ln, str) and ln[1] in asked:
                    self.place[ln[1]] = k
                    k += 1
        for a in self.atoms:
            a.meta = self.meta.get(a.name, {})
            for ln in a.lines:
                if not isinstance(ln, str):
                    if ln[1] in asked:
                        a.text.append("<label>")
                    continue
                head, _, tail = ln.partition(" ")
                strs = STR.findall(tail) if '"' in tail else []

                def ref(m):
                    a.refs.append(m.group(1))
                    return "<>" + (m.group(2) or "").replace("@PLT", "")        # the linker chooses the PLT
                body = SYM.sub(ref, STR.sub("\1", tail) if strs else tail)
                for s in strs:
                    body = body.replace("\1", s, 1)
                a.text.append(f"{head} {body}")
            zeros = [ZERO.get(t) or t.startswith(".zero ") and t[6:].isdigit() and int(t[6:]) for t in a.text]
            if all(zeros) and a.text and not a.code():       # clang writes the zeros of a global by member
                a.text = [f".zero {sum(zeros)}"]


class Side:
    """The program made of several units."""

    def __init__(self, units):
        self.units, self.globals, self.dup = units, {}, []
        for u in units:
            for a in u.atoms:
                if a.name and self.link(u, a.name) != "local":
                    if a.name in self.globals and "weak" not in self.link(u, a.name):
                        self.dup.append(a.name)
                    self.globals[a.name] = a
        self.unit = {u.tu: u for u in units}

    @staticmethod
    def link(u, name):
        """Return the linkage of a name in a unit."""
        m = u.meta.get(name, {})
        vis = next((v for v in (".hidden", ".protected", ".internal") if m.get(v)), "")
        if m.get(".weak"):
            return "weak" + vis
        return "global" + vis if m.get(".globl") or m.get("comm") == ".comm" and not m.get(".local") else "local"

    def reach(self, tu, name):
        """Return (atom, place in it) a reference of a unit reaches, or a text for a name the set does not define."""
        u = self.unit[tu]
        if name in u.inner:
            return u.inner[name], u.place[name]
        a = u.by.get(name) or self.globals.get(name)
        if a is not None:
            return a, None
        m = u.meta.get(name, {})
        return f"{name}{' weak' if m.get('.weak') else ''}{' hidden' if m.get('.hidden') else ''}", None


def base(name):
    """Return a symbol's name without the compiler's number."""
    if name.startswith(".L"):
        return ".L"
    return re.sub(r"(?<=.)\.(\w*?)_\d+$", r".\1_#", name) if not SUFFIX.search(name) else SUFFIX.sub(".#", name)


def show(text, i):
    """Return two lines of an atom for a message."""
    return " | ".join(text[i:i + 2])[:90]


class Compare:
    """The walk over two sides; `faults` and `counts` hold the outcome."""

    def __init__(self, before, after, exports=None):
        self.b, self.a, self.ex = Side(before), Side(after), exports or {}
        self.faults, self.pairs, self.ab, self.ba, self.todo = [], set(), defaultdict(list), defaultdict(list), deque()
        self.bad = set()
        self.run()

    def now(self, name):
        """Return the name an old name has after the move; clang calls a function's static `function.name`."""
        head, dot, tail = name.partition(".")
        return self.ex.get(head, head) + dot + tail

    def fault(self, kind, what, msg):
        """Record a fault, one per symbol and kind."""
        if (kind, what) not in self.bad:
            self.bad.add((kind, what))
            self.faults.append((kind, what, msg))

    def pair(self, x, y, why):
        """Note that x stands for y, and queue the pair."""
        if (id(x), id(y)) in self.pairs:
            return
        self.pairs.add((id(x), id(y)))
        for m, p, q, side in ((self.ab, x, y, "after"), (self.ba, y, x, "before")):
            m[id(p)].append(q)
            if len(m[id(p)]) == 2 and (x.writable() or y.writable()):
                self.fault("state", base(p.name),
                           f"{p!r} is two objects {side} the move: {m[id(p)][0]!r} and {q!r}, by {why!r}")
        self.todo.append((x, y, why))

    def run(self):
        """Pair the names of the program, then all they reach, then what is left."""
        bn, an = defaultdict(list), defaultdict(list)
        for side, t, ren in ((self.b, bn, self.now), (self.a, an, str)):
            for u in side.units:
                for a in u.atoms:
                    if a.name and base(a.name) == a.name:
                        t[ren(a.name)].append(a)
            for n in side.dup:
                self.fault("symbol", n, "defined in two files")
        self.unnamed()
        for n in sorted(set(bn) | set(an)):
            x, y = bn.get(n, []), an.get(n, [])
            if len(x) == 1 and len(y) == 1:
                self.pair(x[0], y[0], "its name")
        self.drain()
        left = [[a for u in t.units for a in u.atoms if id(a) not in m and a.name]
                for m, t in ((self.ab, self.b), (self.ba, self.a))]

        def key(a, ren):
            return base(ren(a.name)), a.section, tuple(a.text)
        have, was = defaultdict(list), defaultdict(list)
        for side, t, ren in ((self.a, have, str), (self.b, was, self.now)):
            for u in side.units:
                for a in u.atoms:
                    t[key(a, ren)].append(a)
        for a in left[0]:
            k = have.get(key(a, self.now), [])
            free = [x for x in k if id(x) not in self.ba] or ([] if a.writable() else k)
            if free:
                self.pair(a, free[0], "content")
            else:
                self.fault("symbol", base(a.name), f"{a!r} is gone")
        for a in left[1]:
            if id(a) in self.ba:
                continue
            k = [] if a.writable() else was.get(key(a, str), [])
            if k:
                self.pair(k[0], a, "content")
            else:
                self.fault("symbol", base(a.name), f"{a!r} is new")
        self.drain()

    def unnamed(self):
        """Compare the unnamed stretches (constructor lists, top-level asm) by section and file."""
        def rows(side, ren):
            out = defaultdict(list)
            for u in side.units:
                for a in u.atoms:
                    if not a.name and (a.text or a.lines) and not a.section.startswith(".note."):
                        out[a.section].append(a.text + [ren(r) for r in a.refs])
            return out
        x, y = rows(self.b, self.now), rows(self.a, str)
        for s in sorted(set(x) | set(y)):
            if x.get(s) != y.get(s):
                same = sorted(map(str, sum(x.get(s, []), []))) == sorted(map(str, sum(y.get(s, []), [])))
                self.fault("lists", s, "the same entries stand in other files, so their order is the linker's"
                           if same else f"{x.get(s)} became {y.get(s)}")

    def drain(self):
        """Compare each queued pair and queue what it reaches."""
        while self.todo:
            self.compare(*self.todo.popleft())

    def compare(self, x, y, why):
        """Compare two atoms, reached from the atom `why`."""
        name = base(self.now(x.name))
        same = name == base(y.name)
        if name == ".L" and isinstance(why, Atom):
            name = f"a constant of {base(why.name)}"
        if not same:
            self.fault("bind", name, f"{x!r} against {y!r}")
            return
        ub, ua = self.b.unit[x.tu], self.a.unit[y.tu]
        lx, ly = Side.link(ub, x.name), Side.link(ua, y.name)
        if lx != ly and x.name not in self.ex:
            self.fault("symbol", name, f"linkage {lx} became {ly}")
        if x.name in self.ex and ly != "global":
            self.fault("symbol", name, f"exported, and its linkage is {ly}")
        mx, my = ({k: v for k, v in m.items() if k in ("type", "size")} for m in (x.meta, y.meta))
        for what, p, q in (("section", x.section, y.section), ("flags", x.flags, y.flags), ("type and size", mx, my)):
            if p != q:
                self.fault("symbol", name, f"{what} {p} became {q}")
        if self.norm_align(x) != self.norm_align(y):
            self.fault("symbol", name, f"alignment `{x.align}` became `{y.align}`")
        if x.text != y.text:
            i = next((i for i, (p, q) in enumerate(zip(x.text, y.text)) if p != q), min(len(x.text), len(y.text)))
            self.fault("code" if x.code() else "bytes", name,
                       f"{len(x.text)} lines, {len(y.text)} after; at {i}: "
                       f"`{show(x.text, i)}` became `{show(y.text, i)}`")
            return
        for r, s in zip(x.refs, y.refs):
            (p, i), (q, j) = self.b.reach(x.tu, r), self.a.reach(y.tu, s)
            if isinstance(p, str) or isinstance(q, str):
                if isinstance(p, str) and isinstance(q, str) and self.now(p) == q:
                    continue
                self.fault("bind", name, f"refers to {p!r}, and after to {q!r}")
            elif i != j:
                self.fault("code", name, f"a label at {i} became {j}")
            else:
                self.pair(p, q, x)

    @staticmethod
    def norm_align(a):
        """Return an atom's alignment in bytes, of data alone."""
        m = re.findall(r"\d+", a.align.split(" ", 1)[1] if " " in a.align else "")
        if a.code() or not m:
            return "code" if a.code() else 1
        v = int(m[0])
        return 1 << v if a.align.startswith(".p2align") else v

    def counts(self):
        """Return how much was compared, before and after."""
        out = []
        for what, f in (("functions", Atom.code), ("objects", lambda a: not a.code())):
            n = [sum(1 for u in s.units for a in u.atoms if a.name and not a.name.startswith(".L") and f(a))
                 for s in (self.b, self.a)]
            out.append(f"{n[0]} and {n[1]} {what}")
        lines = sum(len(a.text) for u in self.b.units for a in u.atoms)
        return f"{', '.join(out)}, {lines} lines, {len(self.pairs)} pairs"


class NotCompiled(Exception):
    """A configuration or a file of it that could not be compiled."""


class Preset:
    """A compile database under a compiler."""

    def __init__(self, preset, compiler, roots):
        self.name = preset + (f", {compiler}" if compiler else "")
        self.compiler = compiler
        for self.root in roots:
            db = os.path.join(self.root, "build", preset, "compile_commands.json")
            if os.path.exists(db):
                break
        else:
            raise NotCompiled(f"{preset} is not configured: no build/{preset}/compile_commands.json")
        with open(db, encoding="utf-8") as f:
            entries = json.load(f)
        self.entries = {}
        for e in sorted(entries, key=lambda e: "/tests/" in " " + e.get("output", "")):      # a test's build comes last
            path = os.path.normpath(os.path.join(e["directory"], e["file"]))
            self.entries.setdefault(os.path.relpath(path, self.root), e)

    def argv(self, entry, tree):
        """Return an entry's command for the revision at tree: no output, debug data or LTO, -O0 last."""
        def here(m):
            path = os.path.join(tree, m.group(1))
            return path if os.path.exists(path) else m.group(0)
        words, out = iter(entry.get("arguments") or shlex.split(entry["command"])), []
        for a in words:
            if a in ("-o", "-MF", "-MT", "-MQ"):
                next(words)
            elif not (a in ("-c", "-MD", "-MMD", "-g") or a.startswith("-flto") or a == "-ffat-lto-objects"
                      or a.endswith(entry["file"])):
                out.append(re.sub(re.escape(self.root) + r"/((?:core|games)\b[^=]*)$", here, a))
        if self.compiler:
            out = [self.compiler, *(a for a in out[1:] if not a.startswith("-W")), "-fdirect-access-external-data"]
        if "mingw" in out[0]:
            out.append("-mcmodel=small")        # else a variable of another file is read through a .refptr
        return [*out, f"-ffile-prefix-map={tree}=openpete", "-fcf-protection=none", "-fno-verbose-asm", "-O0"]

    def unit(self, tree, path, entry, scratch):
        """Compile a file of the revision at tree and return its atoms."""
        strict = STRICT if path.endswith(".c") else []
        r = subprocess.run([*self.argv(entry, tree), *strict, "-S", "-o", scratch, os.path.join(tree, path)],
                           cwd=entry["directory"], stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        if r.returncode:
            text = r.stdout.decode(errors="replace").splitlines()
            raise NotCompiled(f"{path} does not compile: {next((x for x in text if 'error' in x), text[:1])}")
        with open(scratch, encoding="utf-8", errors="replace") as f:
            return Unit(path, f.read())


def lexed(path):
    """Return the tokens of a file but its spaces and comments."""
    with open(path, encoding="utf-8", errors="replace") as f:
        return [t for t in ct.lex(f.read()) if t.kind not in ("ws", "nl", "com")]


class Commit:
    """The files a commit touches, laid out as they stood before and as they stand after."""

    def __init__(self, root, before, after, scratch):
        names = mc.git(root, "diff-tree", "-r", "-z", "--no-renames", "--name-only", before, after).decode()
        self.trees, self.scratch = [], os.path.join(scratch, "out.s")
        self.touched = sorted(p for p in names.split("\0") if p.endswith(SOURCE + HEADER))
        for side, rev in (("before", before), ("after", after)):
            tree = os.path.join(scratch, side)
            os.mkdir(tree)
            tops = mc.git(root, "ls-tree", "--name-only", rev).decode().split("\n")
            wanted = [t for t in tops if t in {"core", "games", *(p.split("/")[0] for p in self.touched)}]
            subprocess.run(["tar", "-x", "-C", tree], input=mc.git(root, "archive", rev, "--", *wanted), check=True)
            self.trees.append(tree)

    def sides(self, path):
        """Return the trees that hold a path."""
        return [t for t in self.trees if os.path.exists(os.path.join(t, path))]

    def changed_headers(self):
        """Return the touched headers that stood before and whose code or directives are not the same now."""
        return [p for p in self.touched if p.endswith(HEADER) and self.trees[0] in self.sides(p)
                and (len(self.sides(p)) == 1 or self.differs(p))]

    def differs(self, path):
        """Return whether a header reads otherwise after than before, the bodies of macros nobody names left out."""
        one, two = ([t.text for t in lexed(os.path.join(tree, path))] for tree in self.trees)
        heads = {t: m.group(0) for t in set(one) ^ set(two) if (m := MACRO.match(t)) and self.unread(m.group(1))}
        return [heads.get(t, t) for t in one] != [heads.get(t, t) for t in two]

    def unread(self, macro):
        """Return whether no C file of either side names a macro but in its one #define: no compiler reads its body."""
        found = 0
        for tree in self.trees:
            r = subprocess.run(["grep", "-rlwZ", "--", macro, tree], stdout=subprocess.PIPE, check=False)
            for path in (p for p in r.stdout.decode().split("\0") if p.endswith(SOURCE + HEADER)):
                found += sum(len(re.findall(rf"\b{macro}\b", t.text)) for t in lexed(path))
        return found == len(self.trees)

    def compare(self, preset, source, exports):
        """Return (Compare, files compiled) of a configuration."""
        done, sides = set(), [[], []]
        for path in (p for p in self.touched if p.endswith(SOURCE)):
            entry = preset.entries.get(path)
            if entry is None and self.sides(path) == [self.trees[1]] and source in preset.entries:
                entry = preset.entries[source]
                print(f"{preset.name}: {path} has no entry in the database and takes the flags of {source}")
            if entry is None:
                continue
            for tree in self.sides(path):
                sides[self.trees.index(tree)].append(preset.unit(tree, path, entry, self.scratch))
            done.add(path)
        if not done:
            raise NotCompiled("builds no file the commit touches")
        return Compare(*sides, exports), done


def judge(root, manifest, before, after, configs=CONFIGS):
    """Compare a commit under every configuration, print the account and return the exit code."""
    common = mc.git(root, "rev-parse", "--path-format=absolute", "--git-common-dir").decode().strip()
    exports = {e["name"]: e.get("as", e["name"]) for e in manifest.get("export", [])}
    differs, missing, built = 0, [], set()
    with tempfile.TemporaryDirectory(prefix="compare-objects.") as scratch:
        commit = Commit(root, before, after, scratch)
        missing += [f"the files that read {h}, whose code changed" for h in commit.changed_headers()]
        for name, compiler in configs:
            try:
                preset = Preset(name, compiler, (root, os.path.dirname(common)))
                c, done = commit.compare(preset, manifest["source"], exports)
            except NotCompiled as e:
                missing.append(f"{name}{', ' + compiler if compiler else ''}: {e}")
                continue
            built |= done
            differs += bool(c.faults)
            print(f"{preset.name}: {'DIFFERENT' if c.faults else 'EQUAL'}; {len(done)} files, {c.counts()}", flush=True)
            for f in c.faults[:SHOW]:
                print("   ", *f)
            if len(c.faults) > SHOW:
                print(f"    and {len(c.faults) - SHOW} more")
        sources = {p for p in commit.touched if p.endswith(SOURCE)}
    missing += [f"{p}, which no configuration builds" for p in sorted(sources - built) if built]
    for m in missing:
        print(f"not compiled: {m}")
    verdict = "DIFFERENT" if differs else "NOT COMPILED, no verdict" if missing else "EQUAL"
    print(f"compare_objects: {verdict}; {len(exports)} exports")
    return 1 if differs else 3 if missing else 0


def main(argv):
    """Command line entry point."""
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("manifest")
    ap.add_argument("--before")
    ap.add_argument("--after", default="HEAD")
    a = ap.parse_args(argv)
    root = mc.git(os.getcwd(), "rev-parse", "--show-toplevel").decode().strip()
    with open(a.manifest, encoding="utf-8") as f:
        manifest = mc.load_manifest(f.read())
    return judge(root, manifest, a.before or a.after + "^", a.after)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
