#!/usr/bin/env python3
"""Check that a commit is one move of code between files and nothing else.

usage: check_move.py MANIFEST [--before REV] [--after REV] [--db NAME=PATH[@COMPILER] ...]

Compares revision `--before` (default: the parent of `--after`) with `--after`
(default HEAD) over the set: the manifest's source, its files, and every C
file in their directories. Checks, each named in the output:

  script    the changed files are those move_code.py writes on `before`, byte
            for byte, its last steps' files included. The ledgers the
            pre-commit hook rewrites in the same commit, when no step wrote
            them, are listed and not compared.
  lines     every line of the set, comments and dead conditional arms
            included, stands in it as often as before; a line that is new is an
            #include, an include guard, a file's opening comment or an
            export's declaration. Read without a compiler.
  code      after preprocessing, under each configuration: every top-level
            declaration, function body and initialiser of the set has the same
            tokens as before, and stands at as many places. A function or
            variable loses `static` only as a manifest export, and every
            declaration of a static, one inside a body included, stands in
            the file of its definition.
  declare   every new declaration in the set has the tokens of its definition's
            head, attributes included, and stands in one place.
  headers   each declaration a file of the set reads from a header outside it
            was read with the same tokens before the move.

Configurations come from compile databases: the source file's command, with
its include paths under core/ and games/ taken from the revision under
check. The defaults are linux-release, the same under clang (thread-role
attributes expand there alone), linux-release-launcher and windows-mingw. A
default whose database is missing is looked for in the main checkout; one that
stays missing fails the check. `__LINE__` reads 0 everywhere, so the names the
profiler scopes paste from it do not differ; `__FILE__` reads one constant, and
its uses in moved code are counted.

Exit 0 pass, 1 fail, 2 refused (an input is missing, or the manifest moves nothing).
"""
import argparse
import functools
import json
import os
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
from collections import Counter, defaultdict

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import c_text as ct  # noqa: E402
import move_code as mc  # noqa: E402

PRESETS = ("linux-release", "linux-release-launcher", "windows-mingw")
CLANG = next((c for c in ("clang-19", "clang-14", "clang") if shutil.which(c)), None)
MARK = re.compile(r'^# (\d+) "((?:[^"\\]|\\.)*)"')
PP_TOKEN = re.compile(r'''[A-Za-z_$][\w$]*|\.?\d(?:[eEpP][+-]|[\w.])*|(?:u8|[LuU])?"(?:\\.|[^"\\])*"|'''
                      r"""[LuU]?'(?:\\.|[^'\\])*'|->|\+\+|--|<<=|>>=|\.\.\.|[-+*/%&|^=<>!]=|&&|\|\||<<|>>|\S""")
FILE_MARK = "<FILE>"


class Fail(Exception):
    """An input the check needs is missing or unusable."""


# --------------------------------------------------------------------------
# Configurations
# --------------------------------------------------------------------------

class Config:
    """One way the source file is compiled: a compiler and its flags."""

    def __init__(self, name, argv, cwd, root):
        self.name, self.argv, self.cwd, self.root = name, argv, cwd, root

    def preprocess(self, tree, path):
        """Return the preprocessed text of a file of the snapshot at tree."""
        def here(p):
            q = os.path.normpath(os.path.join(self.cwd, p))
            rel = os.path.relpath(q, self.root)
            return os.path.join(tree, rel) if rel.split(os.sep)[0] in ("core", "games") else p
        argv = [self.argv[0]]
        for a in self.argv[1:]:
            argv.append("-I" + here(a[2:]) if a.startswith("-I") and len(a) > 2 else a)
        argv += ["-w", "-D__LINE__=0", f'-D__FILE__="{FILE_MARK}"', "-E", os.path.join(tree, path)]
        r = subprocess.run(argv, cwd=self.cwd, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        if r.returncode:
            raise Fail(f"{self.name}: {path} does not preprocess: "
                       f"{r.stderr.decode(errors='replace').strip().splitlines()[:3]}")
        return r.stdout.decode(errors="replace")


def read_config(name, db, source, compiler=None):
    """Return the Config of the source file's entry in a compile database, or of its flags under another compiler."""
    with open(db, encoding="utf-8") as f:
        entries = [e for e in json.load(f) if os.path.normpath(os.path.join(e["directory"], e["file"]))
                   .endswith(os.sep + source)]
    if len(entries) != 1:
        raise Fail(f"{name}: {db} has {len(entries)} entries for {source}")
    e = entries[0]
    argv = e.get("arguments") or shlex.split(e["command"])
    full = os.path.normpath(os.path.join(e["directory"], e["file"]))
    out, skip = [], False
    for a in argv:
        if skip:
            skip = False
        elif a in ("-o", "-MF", "-MT", "-MQ"):
            skip = True
        elif a not in ("-c", "-MD", "-MMD") and not a.endswith(source):
            out.append(a)
    if compiler:
        out = [compiler] + [a for a in out[1:] if not a.startswith("-W")]
    return Config(name, out, e["directory"], full[:-len(source) - 1])


def configurations(root, source, given):
    """Return the Configs of --db arguments, or of the default presets."""
    if given:
        out = []
        for g in given:
            name, _, db = g.partition("=")
            db, _, compiler = db.partition("@")
            out.append(read_config(name, db, source, compiler))
        return out
    if CLANG is None:
        raise Fail("no clang: the thread-role attributes cannot be read")
    main = os.path.dirname(os.path.abspath(
        mc.git(root, "rev-parse", "--path-format=absolute", "--git-common-dir").decode().strip()))
    out = []
    for p in PRESETS:
        for base in (root, main):
            db = os.path.join(base, "build", p, "compile_commands.json")
            if os.path.exists(db):
                out.append(read_config(p, db, source))
                if p == PRESETS[0]:
                    out.append(read_config(f"{p}, {CLANG}", db, source, CLANG))
                break
        else:
            raise Fail(f"no compile database of {p}; configure it, or name the databases with --db")
    return out


# --------------------------------------------------------------------------
# Preprocessed units
# --------------------------------------------------------------------------

class Unit:
    """One top-level declaration or definition of preprocessed text."""
    __slots__ = ("toks", "file", "line")

    def __init__(self, toks, file, line):
        self.toks, self.file, self.line = toks, file, line

    def classify(self):
        """Return (kind, names) as c_text reads them."""
        kind = {True: "id", False: "p"}
        return ct.classify([ct.Tok(kind[bool(re.match(r"[A-Za-z_$]", t)) and '"' not in t], t, 0, 0)
                            for t in self.toks])


@functools.lru_cache(maxsize=None)
def pp_tokens(line):
    """Return the tokens of a preprocessed line."""
    return tuple(PP_TOKEN.findall(line))


def units(text):
    """Split preprocessed text into units, each at the file and line its first token stands at."""
    out, cur, depth, file, line, start = [], [], 0, "", 0, ("", 0)
    opens = False
    for ln in text.split("\n"):
        m = MARK.match(ln)
        if m:
            line, file = int(m.group(1)), m.group(2).replace("\\\\", "\\")
            continue
        for t in ((ln,) if ln.startswith("#") else pp_tokens(ln)):
            if not cur:
                start = (file, line)
                opens = False
            cur.append(t)
            if t in ("(", "[", "{"):
                if t == "{" and depth == 0 and not opens:
                    opens = opens_body(cur[:-1])
                depth += 1
            elif t in (")", "]", "}"):
                depth -= 1
            if depth == 0 and (t == ";" or (t == "}" and opens) or (len(cur) == 1 and t.startswith("#") and len(t) > 1)):
                out.append(Unit(cur, *start))
                cur = []
        line += 1
    if cur:
        out.append(Unit(cur, *start))
    return out


def opens_body(toks):
    """Return whether a `{` after these tokens opens a function body."""
    depth, prev, found = 0, "", False
    for t in toks:
        if depth == 0 and t in ("typedef", "="):
            return False
        if t == "(" and depth == 0 and re.match(r"[A-Za-z_]", prev) and \
                prev not in ("__attribute__", "__declspec", "__asm__", "asm", "_Alignas", "_Atomic", "__typeof__"):
            found = True
        depth += (t in ("(", "[", "{")) - (t in (")", "]", "}"))
        prev = t
    return found


def tokens_differ(a, b):
    """Return the first differing tokens of two units with a little context."""
    for i, (x, y) in enumerate(zip(a, b)):
        if x != y:
            return f"`{' '.join(a[max(0, i - 4):i + 4])}` became `{' '.join(b[max(0, i - 4):i + 4])}`"
    return f"{len(a)} tokens became {len(b)}"


# --------------------------------------------------------------------------
# The check
# --------------------------------------------------------------------------

class Check:
    """The comparison of two revisions; `faults` holds (check, message) pairs."""

    def __init__(self, root, manifest, before, after, configs, steps=None):
        self.root, self.m, self.configs, self.steps = root, manifest, configs, steps
        self.before, self.after = mc.Tree(root, before), mc.Tree(root, after)
        self.names = {e["name"]: e.get("as", e["name"]) for e in manifest.get("export", [])}
        self.exports = set(self.names.values())
        self.renames = {a: b for a, b in self.names.items() if a != b}
        self.moved = {n for f in manifest["file"] for _, n in mc.named(f)}
        self.faults, self.counts, self.sets = [], [], {}

    def fault(self, check, msg):
        """Record one fault."""
        self.faults.append((check, msg))

    def set_of(self, tree):
        """Return the paths of the set in a tree."""
        if tree in self.sets:
            return self.sets[tree]
        paths = {self.m["source"], *(f["path"] for f in self.m["file"])}
        dirs = {os.path.dirname(f["path"]) for f in self.m["file"]} - {os.path.dirname(self.m["source"])}
        paths |= {p for p in tree.paths if os.path.dirname(p) in dirs and p.endswith((".c", ".h"))}
        self.sets[tree] = sorted(p for p in paths if p in tree.paths)
        return self.sets[tree]

    def run(self):
        """Run every check."""
        self.script()
        self.lines()
        with tempfile.TemporaryDirectory(prefix="check_move.") as d:
            for tree, name in ((self.before, "before"), (self.after, "after")):
                os.mkdir(os.path.join(d, name))
                tops = sorted({p.split("/")[0] for p in tree.paths} & {"core", "games"})
                paths = [p for p in tops if p == "core"] or tops
                tar = mc.git(self.root, "archive", tree.rev, *paths)
                subprocess.run(["tar", "-x", "-C", os.path.join(d, name)], input=tar, check=True)
            for c in self.configs:
                self.preprocessed(c, os.path.join(d, "before"), os.path.join(d, "after"))

    def script(self):
        """Compare the commit with the script's output on its parent."""
        mv = mc.Move(self.m, self.before, steps=self.steps)
        out = mv.run()
        changed = {p for p in mc.git(self.root, "diff", "--no-renames", "--name-only", "-z",
                                     self.before.rev, self.after.rev).decode().split("\0") if p}
        hook = {p for p in changed if p in mc.HOOK_WRITTEN and p not in mv.stepped}
        same = 0
        for p in sorted((set(out) | changed) - hook):
            want = out.get(p, self.before.read(p))
            if self.after.read(p) == want:
                same += 1
                continue
            self.fault("script", f"{p}: " + ("the script does not write it" if p not in out
                                             else "not the script's output"))
        self.counts.append(f"script: {same} files equal the script's output"
                           + (f"; hook-written, not compared: {', '.join(sorted(hook))}" if hook else "")
                           + f"; {len(mv.stepped)} written by steps"
                           + (f"; SKIPPED: {', '.join(mv.steps.without)}" if mv.steps.without else ""))

    def lines(self):
        """Compare the two sets line by line, order apart."""
        def ledger(tree, renames):
            c = Counter()
            for p in self.set_of(tree):
                for ln in self._mark(ct.rename(tree.read(p), renames)).split("\n"):
                    ln = ln.strip()
                    c[re.sub(r"^static\s+", "", ln) if self._exported(ln) else ln] += 1
            del c[""]
            return c
        a, b = ledger(self.before, self.renames), ledger(self.after, {})
        lost, new = a - b, b - a
        gone = Counter()
        allowed, protos = self._new_lines()
        for ln, n in list(lost.items()):
            if ln in protos["dropped"]:
                gone[ln] += n
                del lost[ln]
        for ln, n in lost.items():
            self.fault("lines", f"lost{f' {n} times' if n > 1 else ''}: {ln}")
        for ln, n in new.items():
            if n > allowed[ln]:
                self.fault("lines", f"new: {ln}")
        self.counts.append(f"lines: {sum(a.values())} before, {sum(b.values())} after; {sum(lost.values())} lost, "
                           f"{sum(gone.values())} of dropped declarations, {sum(new.values())} new")

    def _exported(self, ln):
        return ln.startswith("static ") and any(re.search(r"\b%s\b" % re.escape(n), ln) for n in self.exports)

    def _new_lines(self):
        """Return the lines a move may add, and those of the declarations it may drop."""
        allowed, dropped = Counter(), set()
        for f in self.m["file"]:
            p = f["path"]
            if p in self.before.paths or p not in self.after.paths:
                continue
            for ln in f.get("comment", "").split("\n"):
                allowed[self._mark(ln.strip())] += 1
            if p.endswith(".h"):
                g = mc.guard(p)
                allowed.update([f"#ifndef {g}", f"#define {g}", f"#endif /* {g} */"])
        incs = [i for f in self.m["file"] for i in f.get("includes", [])]
        for f in self.m["file"]:
            if f.get("header"):
                incs.append('"%s"' % os.path.relpath(f["header"], os.path.dirname(f["path"])))
            incs.append('"%s"' % os.path.relpath(f["path"], os.path.dirname(self.m["source"])))
        for i in incs:
            allowed[self._mark(f"#include {i}")] += 1
        for tree, renames, mine in ((self.before, self.renames, None), (self.after, {}, 1)):
            for p in self.set_of(tree):
                for c in walk(ct.chunks(ct.rename(tree.read(p), renames))):
                    ns = set(c.names) & self.exports
                    if not ns or (
                            c.kind != "proto" and not c.text.lstrip().startswith("extern ")
                            and (mine or c.kind != "var" or "=" in c.text)):
                        continue
                    for ln in c.text.split("\n"):
                        ln = ln.strip()
                        if mine:
                            allowed[ln] += 1
                        else:
                            dropped.add(re.sub(r"^static\s+", "", ln))
        return allowed, {"dropped": dropped}

    def _mark(self, ln):
        """Return text with every file of the move under one name, so a rewritten mention does not differ."""
        ln = ln.replace(os.path.dirname(self.m["source"]) + "/", "")
        for q in {self.m["source"], *(f["path"] for f in self.m["file"])}:
            ln = ln.replace(os.path.basename(q), FILE_MARK)
        return ln

    # -- preprocessed -------------------------------------------------------

    def _view(self, config, snap, tree):
        """Return (units of the set by place, units of each outside header per file)."""
        inside, outside = {}, {}
        for p in self.set_of(tree):
            if not p.endswith(".c"):
                continue
            mine = defaultdict(list)
            for i, u in enumerate(units(config.preprocess(snap, p))):
                f = os.path.normpath(os.path.join(config.cwd, u.file))
                rel = os.path.relpath(f, snap)
                if not rel.startswith(".."):
                    f = rel
                if f in tree.paths and f in self.set_of(tree):
                    inside[(f, u.line, tuple(u.toks))] = u
                else:
                    mine[f].append(tuple(u.toks))
            outside[p] = mine
        return inside, outside

    def preprocessed(self, config, snap_a, snap_b):
        """Compare the two sets as one configuration's compiler reads them."""
        a_in, a_out = self._view(config, snap_a, self.before)
        b_in, b_out = self._view(config, snap_b, self.after)
        ren = lambda toks: tuple(self.renames.get(t, t) if i == 0 or toks[i - 1] not in (".", "->") else t  # noqa: E731
                                 for i, t in enumerate(toks))
        a, b = defaultdict(list), defaultdict(list)
        for (f, ln, toks), u in a_in.items():
            a[ren(toks)].append((f, ln, u))
        for (f, ln, toks), u in b_in.items():
            b[toks].append((f, ln, u))
        gone = {k: v for k, v in a.items() if len(v) > len(b.get(k, []))}
        come = {k: v for k, v in b.items() if len(v) > len(a.get(k, []))}
        self._pair_exports(gone, come, a)
        self._declared(config, a, b, gone, come)
        self._report(config, gone, come, a, b)
        self._statics(config, a_in, b_in)
        moved = [(k, v) for k, v in b.items() if any(f != self.m["source"] for f, _, _ in v)]
        kinds = Counter(v[0][2].classify()[0] for _, v in moved)
        paste = sum(k.count(f'"{FILE_MARK}"') for k, _ in moved)
        line = sum(1 for k, _ in moved for t in k if t.endswith("_0") and t.startswith("op_prof_"))
        outside = self._outside(config, a_out, b_out)
        self.counts.append(f"{config.name}: {len(a_in)} units before, {len(b_in)} after; outside the source file "
                           + ", ".join(f"{n} {k}" for k, n in sorted(kinds.items()))
                           + f"; {outside} outside headers read the same; in moved code {paste} __FILE__, "
                           f"{line} profiler names")

    @staticmethod
    def _has_full(k, a):
        """Return whether a variable's unit is tentative, an initialised one of the same head standing beside it."""
        return any(len(x) > len(k) and x[:len(k) - 1] == k[:-1] and x[len(k) - 1] == "=" for x in a)

    def _pair_exports(self, gone, come, a):
        """Take off each definition that differs by an export's `static` alone."""
        for k in list(gone):
            names = set(gone[k][0][2].classify()[1]) & (self.exports | set(self.renames))
            names = {self.renames.get(n, n) for n in names}
            if not names or "static" not in k:
                continue
            bare = tuple(t for i, t in enumerate(k) if t != "static" or i > 3)
            if gone[k][0][2].classify()[0] == "proto" or ("=" not in k and self._has_full(k, a)):
                del gone[k]                     # the header declares it; _declared compares that one
            elif bare in come and len(gone[k]) == 1 and len(come[bare]) == 1:
                del gone[k], come[bare]

    def _declared(self, config, a, b, gone, come):
        """Take off each new declaration that repeats its definition's head."""
        heads = defaultdict(set)
        for k, v in b.items():
            kind, names = v[0][2].classify()
            if kind == "func":
                heads[names[0]].add(k[:body_at(k)])
            elif kind == "var" and k[0] != "extern":
                heads[names[0]].add(k[:k.index("=")] if "=" in k else k[:-1])
        for k in list(come):
            kind, names = come[k][0][2].classify()
            if kind != "proto" and k[0] != "extern":
                continue
            head = tuple(t for t in k[:-1] if t != "extern")
            if head in heads.get(names[0], ()):
                if len(come[k]) > 1:
                    self.fault("declare", f"{config.name}: {names[0]} is declared at {places(come[k])}")
                del come[k]
            else:
                self.fault("declare", f"{config.name}: the declaration of {names[0]} is not its definition's head")
                del come[k]

    def _statics(self, config, a_in, b_in):
        """Fault a static whose declarations, or a body's `extern` of it, came to stand in two files."""
        def homes(view, renames):
            at, uses = defaultdict(set), defaultdict(set)
            for (f, _, toks), u in view.items():
                if "static" in toks[:4]:
                    kind, names = u.classify()
                    if kind in ("func", "var", "proto"):
                        for n in names:
                            at[renames.get(n, n)].add(f)
                for i, t in enumerate(toks):
                    if t == "extern" and i:
                        end = toks.index(";", i)
                        for n in Unit(toks[i:end + 1], f, 0).classify()[1]:
                            uses[renames.get(n, n)].add(f)
            return at, uses
        was, used = homes(a_in, self.renames)
        now, uses = homes(b_in, {})
        for n, files in now.items():
            if len(files) > len(was.get(n, ())) and n in was:
                self.fault("code", f"{config.name}: static {n} is declared in {' and '.join(sorted(files))}: "
                                   "each file has its own")
        for n in used:
            if n in was and n in now and uses[n] - now[n]:
                self.fault("code", f"{config.name}: a body in {', '.join(sorted(uses[n] - now[n]))} declares "
                                   f"{n} extern, a static of {', '.join(sorted(now[n]))}")

    def _report(self, config, gone, come, a, b):
        by_name = defaultdict(list)
        for k, v in come.items():
            kind, names = v[0][2].classify()
            by_name[(kind, tuple(names))].append(k)
        for k, v in gone.items():
            kind, names = v[0][2].classify()
            names = [self.renames.get(n, n) for n in names]
            what = f"{kind} {', '.join(map(str, names)) or ' '.join(k[:6])}"
            same = by_name.get((kind, tuple(names)))
            if same:
                n = same.pop()
                if not same:
                    del by_name[(kind, tuple(names))]
                was, now = "static" in k[:4], "static" in n[:4]
                if was != now and [t for t in k if t != "static"] == [t for t in n if t != "static"]:
                    self.fault("code", f"{config.name}: {what} {'loses' if was else 'gains'} `static`, "
                                       "which the manifest does not say")
                else:
                    if set(map(str, names)) & self.exports:
                        k, n = ([t for i, t in enumerate(x) if t != "static" or i > 3] for x in (k, n))
                    self.fault("code", f"{config.name}: {what}: {tokens_differ(k, n)}")
            else:
                self.fault("code", f"{config.name}: {what} stands at {len(v)} place(s) before and "
                                   f"{len(b.get(k, []))} after")
        for (kind, names), ks in by_name.items():
            for k in ks:
                self.fault("code", f"{config.name}: {kind} {', '.join(map(str, names))} stands at "
                                   f"{places(come[k])}, {len(a.get(k, []))} place(s) before")

    def _outside(self, config, a_out, b_out):
        """Compare each outside header as every file of the set reads it with the source's reading before."""
        ref = defaultdict(set)
        for heads in a_out.values():
            for h, us in heads.items():
                ref[h].update(us)
        known = set().union(*ref.values())      # stddef.h and its like share a declaration between headers
        n, fresh = 0, set()
        for p, heads in b_out.items():
            for h, us in heads.items():
                odd = [u for u in us if u not in known] if h in ref else []
                if h not in ref:
                    fresh.add(h)
                elif odd:
                    near = max(ref[h], key=lambda u: len(os.path.commonprefix([u, odd[0]])))
                    self.fault("headers", f"{config.name}: {os.path.basename(h)} reads otherwise in {p}: "
                                          f"{tokens_differ(near, odd[0])}")
                else:
                    n += 1
        if fresh:
            self.counts.append(f"{config.name}: read by no file of the set before: "
                               + ", ".join(sorted(map(os.path.basename, fresh))))
        return n


def walk(chs):
    """Yield chunks, those inside conditional regions included."""
    for c in chs:
        yield c
        yield from walk(c.inner)


def places(v):
    """Return the places of a unit as text."""
    return " and ".join(f"{f}:{ln}" for f, ln, _ in v)


def body_at(toks):
    """Return the index at which a function's body opens."""
    depth = 0
    for i, t in enumerate(toks):
        if t == "{" and depth == 0:
            return i
        depth += (t in ("(", "[", "{")) - (t in (")", "]", "}"))
    return len(toks)


def main(argv):
    """Run the check; return the exit status."""
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("manifest")
    ap.add_argument("--before")
    ap.add_argument("--after", default="HEAD")
    ap.add_argument("--db", action="append", default=[])
    ap.add_argument("--without-step", action="append", default=[], metavar="NAME")
    ap.add_argument("--steps", default=mc.STEPS, help="another list of move_code.py's last steps")
    ap.add_argument("--root", default=".")
    a = ap.parse_intermixed_args(argv)
    try:
        root = mc.git(a.root, "rev-parse", "--show-toplevel").decode().strip()
        after = mc.git(root, "rev-parse", f"{a.after}^{{commit}}").decode().strip()
        before = mc.git(root, "rev-parse", f"{a.before or after + '^'}^{{commit}}").decode().strip()
        with open(a.manifest, encoding="utf-8") as f:
            manifest = mc.load_manifest(f.read())
        c = Check(root, manifest, before, after, configurations(root, manifest["source"], a.db),
                  mc.Steps(a.steps, a.without_step))
        c.run()
    except (Fail, mc.Refusal, ct.SplitError, OSError) as e:
        print(f"check_move: REFUSED: {e}", file=sys.stderr)
        return 2
    print("\n".join("  " + ln for ln in c.counts))
    for check, msg in c.faults[:60]:
        print(f"FAULT {check}: {msg}")
    if c.faults:
        print(f"check_move: FAIL, {len(c.faults)} fault(s): "
              + ", ".join(f"{k} {n}" for k, n in sorted(Counter(k for k, _ in c.faults).items())))
        return 1
    print(f"check_move: PASS, {len(c.moved)} names moved, {len(c.exports)} exported")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
