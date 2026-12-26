#!/usr/bin/env python3
"""Move functions, types, macros and variables between C files from a manifest.

usage: move_code.py plan   MANIFEST [--rev REV]        what the move does, no write
       move_code.py apply  MANIFEST [--partial]        write the move into the working tree
       move_code.py rebase MANIFEST --onto MOVE TIP    carry the commits of TIP over the commit MOVE

The result depends on the manifest and the tree alone. `plan` and `apply`
print the counts and refuse a move they cannot make whole. `--partial` lists a
manifest name the tree lacks, or a patch under tests/ that does not apply, and
goes on; `rebase` works that way.

Manifest (TOML, scripts/split/moves/):
  source         the file the code leaves
  include_after  the source line `#include` this names gets the new headers after it
  cmake          the CMakeLists.txt whose source list gains each new .c file
  rename_in      other files whose text takes the renames as whole words
  [[file]]       path, comment (the file's opening comment), includes,
                 header (of a .c file: takes the prototypes of its exports),
                 include_in_source (a header: default true), and the names it
                 takes: functions, types, macros, variables; comments: words of
                 a free-standing comment that goes there too
  [[export]]     name, as (default: the name), header: a static that gains
                 external linkage, moved or left in the source

A chunk moves with the comment lines that stand on it without a blank line, a
free-standing comment with the code on both its sides.
A conditional region moves whole or not at all. An exported function's doc
comment goes to its declaration, which repeats the signature with its
attributes; its other declarations are dropped. A static's tentative
definitions and forward declarations go where the definition goes. A mention of a moved name
beside the source file's name, in any tracked file, takes the new file's name.
A hunk of a patch under tests/ whose lines moved follows them.

Last steps (steps.toml beside this script) rewrite ledgers that key rows by
file: each has a name, a command, the paths it reads and those it may write. It
runs in a temporary directory that holds the read paths as they stand after
the move and is handed a second one, {before}, with the same paths as they
stood; its program comes from the checkout this script is in. {moves} is a
file of `<name><TAB><old path><TAB><new path>` lines and {renames} one of
`<old><TAB><new>`, the forms --moves and --renames write. A step that fails is
refused by name; --without-step NAME skips it, and the account says so.
"""
import argparse
import os
import re
import subprocess
import sys
import tempfile
from collections import Counter

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import c_text as ct  # noqa: E402

try:
    import tomllib
except ImportError:
    import tomli as tomllib

HERE = os.path.dirname(os.path.abspath(__file__))
STEPS = os.path.join(HERE, "steps.toml")
KINDS = {"functions": "func", "types": "type", "macros": "macro", "variables": "var"}
# Text that keeps an old file name: history, ledgers the hooks write, and this tool.
UNTOUCHED = ("CHANGELOG", "baselines/", "tests/golden/", "third_party/", "scripts/split/")
# The ledgers the pre-commit hook rewrites in the same commit.
HOOK_WRITTEN = ("baselines/complexity/cognitive.tsv", "baselines/docs/undocumented.tsv",
                "baselines/thread-roles/deferred.tsv", "baselines/thread-roles/unannotated.tsv",
                "baselines/tidy/linux-release.tsv", "baselines/warnings/linux-release.tsv",
                "baselines/warnings/windows-mingw.tsv")
HUNK = re.compile(r"^@@ -(\d+)(?:,\d+)? \+(\d+)(?:,\d+)? @@(.*)$")


class Refusal(Exception):
    """The move cannot be made whole."""


def git(root, *args, data=None, env=None):
    """Run git in root and return its output; a failure raises with git's own message."""
    clean = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
    r = subprocess.run(["git", "-C", root, *args], input=data, env={**clean, **(env or {})},
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    if r.returncode:
        raise Refusal(f"git {' '.join(args[:3])}: {r.stderr.decode().strip()}")
    return r.stdout


class Tree:
    """The tracked files of a repository, at a revision or in the working tree (rev None)."""

    def __init__(self, root, rev=None):
        self.root, self.rev = root, rev
        cmd = ["ls-tree", "-r", "-z", "--name-only", rev] if rev else ["ls-files", "-z"]
        self.paths = set(git(root, *cmd).decode().split("\0")) - {""}

    def read(self, path):
        """Return a file's text, or None when the tree does not hold it."""
        if path not in self.paths:
            return None
        if self.rev:
            return git(self.root, "cat-file", "blob", f"{self.rev}:{path}").decode()
        try:
            with open(os.path.join(self.root, path), encoding="utf-8", newline="") as f:
                return f.read()
        except FileNotFoundError:
            return None

    def grep(self, word):
        """Return the text files that hold word."""
        cmd = ["grep", "-IlzF", "-e", word] + ([self.rev] if self.rev else [])
        try:
            out = git(self.root, *cmd).decode().split("\0")
        except Refusal:
            return []
        return sorted(p.split(":", 1)[1] if self.rev else p for p in out if p)


class Steps:
    """The last steps of a move, those skipped by name apart."""

    def __init__(self, path=STEPS, without=()):
        with open(path, "rb") as f:
            self.steps = tomllib.load(f).get("step", [])
        for s in self.steps:
            if set(s) != {"name", "run", "reads", "writes"}:
                raise Refusal(f"{path}: a step has name, run, reads and writes: {s}")
        unknown = set(without) - {s["name"] for s in self.steps}
        if unknown:
            raise Refusal(f"--without-step: no step is named {sorted(unknown)}")
        self.without = [s["name"] for s in self.steps if s["name"] in without]

    def run(self, mv):
        """Run each step on the tree as the move leaves it and take the files it changed into mv.out."""
        for s in self.steps:
            if s["name"] in self.without:
                mv.notes.append(f"step {s['name']} was SKIPPED")
                continue
            with tempfile.TemporaryDirectory(prefix="move_step.") as d:
                self._one(s, mv, d)

    @staticmethod
    def _one(s, mv, d):
        """Lay out the two trees of one step, run it and read back what it wrote."""
        args = {"{" + n + "}": os.path.join(d, n) for n in ("before", "after", "moves", "renames")}
        before, after = args["{before}"], args["{after}"]
        os.mkdir(before)
        os.mkdir(after)
        for p in sorted(mv.tree.paths | set(mv.out)):
            if p.startswith(tuple(s["reads"])):
                old = mv.tree.read(p)
                if old is not None:
                    write_file(os.path.join(before, p), old)
                write_file(os.path.join(after, p), mv.out.get(p, old))
        write_file(args["{moves}"], mv.moves_text())
        write_file(args["{renames}"], mv.renames_text())
        prog, *rest = s["run"]
        full = os.path.join(HERE, "..", "..", prog)
        if not os.path.exists(full):
            raise Refusal(f"step {s['name']}: {prog} does not exist (--without-step {s['name']} skips it)")
        r = subprocess.run([sys.executable, full, *(args.get(a, a) for a in rest)], cwd=after,
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        if r.returncode:
            said = r.stdout.decode(errors="replace").strip().splitlines()
            raise Refusal(f"step {s['name']}: exit {r.returncode}: {said[-1] if said else 'no output'} "
                          f"(--without-step {s['name']} skips it)")
        for base, _, names in os.walk(after):
            for n in names:
                p = os.path.relpath(os.path.join(base, n), after)
                with open(os.path.join(after, p), encoding="utf-8", newline="") as f:
                    text = f.read()
                if text == mv.out.get(p, mv.tree.read(p)):
                    continue
                if not p.startswith(tuple(s["writes"])):
                    raise Refusal(f"step {s['name']}: it wrote {p}, which its `writes` does not hold")
                mv.out[p] = text
                mv.stepped.add(p)
                mv.count["files written by steps"] += 1


def write_file(path, text):
    """Write text to path, making its directory."""
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="") as f:
        f.write(text)


def load_manifest(text):
    """Parse a manifest and check its shape."""
    m = tomllib.loads(text)
    known = {"source", "include_after", "cmake", "rename_in", "file", "export"}
    if set(m) - known:
        raise Refusal(f"manifest: unknown key {sorted(set(m) - known)}")
    for f in m.get("file", []):
        extra = set(f) - {"path", "comment", "includes", "header", "include_in_source", "comments", *KINDS}
        if extra or "path" not in f:
            raise Refusal(f"manifest: file entry needs a path and takes no {sorted(extra)}")
    for e in m.get("export", []):
        if set(e) - {"name", "as", "header"} or not {"name", "header"} <= set(e):
            raise Refusal(f"manifest: export entry {e} needs name and header")
    wanted = Counter(k for f in m["file"] for k in named(f))
    twice = [n for (_, n), c in wanted.items() if c > 1]
    if twice:
        raise Refusal(f"manifest: named twice: {twice}")
    return m


def name_groups(chunk):
    """Return the groups of (kind, name) of a chunk; a manifest that takes the chunk names one of each group.

    A type's tag, typedef name and enumerators are one group; each variable
    or macro is its own, and a conditional region has those of all it holds.
    """
    if chunk.kind == "cond":
        return [g for c in chunk.inner for g in name_groups(c)]
    if chunk.kind == "proto":
        return []
    return [chunk.keys()] if chunk.kind == "type" else [[k] for k in chunk.keys()]


def named(entry):
    """Return the (kind, name) pairs a file entry takes."""
    return [(k, n) for key, k in KINDS.items() for n in entry.get(key, [])]


# --------------------------------------------------------------------------
# Signatures
# --------------------------------------------------------------------------

def split_doc(text):
    """Split a comment chunk run into (plain comments, the doxygen comment that ends it)."""
    toks = [t for t in ct.lex(text) if t.kind == "com"]
    for t in reversed(toks):
        if t.text.startswith(("/**", "/*!", "///", "//!")):
            first = t
            for u in toks:
                if t.text.startswith("//") and u.text[:3] == t.text[:3]:
                    first = u
                    break
            return text[:first.start], text[first.start:]
    return text, ""


def drop_static(sig):
    """Return a signature without `static`, its continuation lines moved left by what that removed."""
    toks = ct.lex(sig)
    for i, t in enumerate(toks):
        if t.kind == "id" and t.text == "static":
            end = toks[i + 1].end if i + 1 < len(toks) and toks[i + 1].kind == "ws" else t.end
            return shift_lines(sig[:t.start] + sig[end:], t.start - end)
    raise Refusal(f"not a static: {sig.strip().splitlines()[0]}")


def shift_lines(sig, by):
    """Move the lines after the first by `by` columns when they are aligned to its text."""
    head, *rest = sig.split("\n")
    out = [head]
    for ln in rest:
        pad = len(ln) - len(ln.lstrip(" "))
        if by < 0 and pad > 8 and ln.strip():
            ln = ln[min(-by, pad):]
        elif by > 0 and pad > 8 and ln.strip():
            ln = " " * by + ln
        out.append(ln)
    return "\n".join(out)


def head_end(text):
    """Return the offset at which a function chunk's body opens."""
    depth, seen = 0, []
    for t in ct.lex(text):
        if t.kind in ("ws", "nl", "com", "dir"):
            continue
        if t.text == "{" and depth == 0 and ct.is_function_open(seen):
            return t.start
        depth += (t.text in "([{" and t.kind == "p") - (t.text in ")]}" and t.kind == "p")
        seen.append(t)
    raise Refusal(f"no body in {text.splitlines()[0]}")


def owed_tags(doc, sig):
    """Return the doc tags the header declaration needs and doc lacks."""
    elems = ct._strip_attributes(ct.flatten(ct.code(ct.lex(sig))))
    owed = [] if re.search(r"[@\\](brief|short)\b", doc) else ["@brief"]
    k = next(i for i, e in enumerate(elems) if isinstance(e, tuple) and e[0] == "(")
    part = []
    for e in ct.flatten(elems[k][1]) + [ct.Tok("p", ",", 0, 0)]:
        if ct._is(e, ","):
            words = [t for t in part if isinstance(t, ct.Tok) and t.kind == "id"]
            name = ct._declarator(part)[0] if len(words) > 1 or len(part) > len(words) else None
            if name and not re.search(r"[@\\]param(?:\[[a-z,]+\])?\s+%s\b" % re.escape(name), doc):
                owed.append(f"@param {name}")
            part = []
        else:
            part.append(e)
    ret = [e.text for e in elems[:k - 1] if isinstance(e, ct.Tok) and e.text not in ("static", "inline", "extern")]
    if ret != ["void"] and not re.search(r"[@\\](return|returns|result)\b", doc):
        owed.append("@return")
    return owed


# --------------------------------------------------------------------------
# The move
# --------------------------------------------------------------------------

class Move:
    """One application of a manifest to a tree: the files it writes, its counts and its notes."""

    def __init__(self, manifest, tree, partial=False, steps=None):
        self.m, self.tree, self.partial = manifest, tree, partial
        self.steps, self.stepped = steps or Steps(), set()
        self.out, self.count, self.notes = {}, Counter(), []
        self.source = manifest["source"]
        self.exports = {e["name"]: e for e in manifest.get("export", [])}
        self.names = {n: e["as"] for n, e in self.exports.items() if e.get("as", n) != n}
        self.moved_to = {}        # moved or exported name -> the file that defines it
        self.protos = {}          # header -> [text]
        self.homes = {}           # a moved chunk's first (kind, name) -> file entry path

    def run(self):
        """Compute every written file into self.out and return it."""
        text = self.tree.read(self.source)
        if text is None:
            raise Refusal(f"{self.source}: not in the tree")
        self.before = text
        self.chs = ct.chunks(text)
        if ct.render(self.chs) != text:
            raise Refusal(f"{self.source}: the split does not give the text back")
        self._runs()
        self._assign()
        self._check_new_names()
        self._cut()
        self._write_targets()
        self._write_source()
        self._cmake()
        self._patches()
        self._mentions()
        self._rename_in()
        self.steps.run(self)
        return self.out

    def moves_text(self):
        """Return the `<name><TAB><old path><TAB><new path>` lines, the names as they were."""
        return "".join(f"{n}\t{self.source}\t{p}\n" for n, p in sorted(self.moved_to.items()) if p != self.source)

    def renames_text(self):
        """Return the `<old><TAB><new>` lines."""
        return "".join(f"{a}\t{b}\n" for a, b in sorted(self.names.items()))

    def _runs(self):
        """Group the chunks into runs: a chunk that is no comment with the comments standing on it."""
        self.runs, pend = [], []
        for c in self.chs:
            if pend and c.blank:
                self.runs += [[p] for p in pend]
                pend = []
            pend.append(c)
            if c.kind != "comment":
                self.runs.append(pend)
                pend = []
        self.runs += [[p] for p in pend]

    def _assign(self):
        """Give each run its target file, or None; refuse a name that is missing or half a chunk."""
        want = {k: f["path"] for f in self.m["file"] for k in named(f)}
        defined = Counter(k for r in self.runs for k in set(r[-1].keys()))
        missing = [k for k in want if k not in defined]
        exported = [n for n in self.exports if ("func", n) not in defined and ("var", n) not in defined]
        if missing or exported:
            said = [f"{k} {n}" for k, n in missing] + [f"export {n}" for n in exported]
            if not self.partial:
                raise Refusal(f"{self.source} does not define: {', '.join(said)}")
            self.notes.append(f"in the manifest and not in this tree: {', '.join(said)}")
            for n in exported:
                del self.exports[n]
                self.names.pop(n, None)
        twice = [n for (k, n), c in defined.items() if c > 1 and k != "var" and ((k, n) in want or n in self.exports)]
        if twice:
            raise Refusal(f"defined more than once in {self.source}: {twice}")
        self.target = []
        for r in self.runs:
            groups = [g for g in name_groups(r[-1]) if g]
            hit = [next(k for k in g if k in want) for g in groups if any(k in want for k in g)]
            if hit and len(hit) < len(groups):
                left = [g[0][1] for g in groups if not any(k in want for k in g)]
                raise Refusal(f"line {r[-1].line}: {hit[0][1]} shares a declaration or a "
                              f"conditional region with {left}, which the manifest does not name")
            homes = {want[k] for k in hit}
            if len(homes) > 1:
                raise Refusal(f"line {r[-1].line}: one declaration goes to {sorted(homes)}")
            self.target.append(homes.pop() if homes else None)
            for k in hit:
                self.moved_to[k[1]] = self.target[-1]
                self.count[k[0]] += 1
        for n, e in self.exports.items():
            self.moved_to.setdefault(n, self.source)
            home = next((f for f in self.m["file"] if f["path"] == self.moved_to[n]), None)
            if home and home["path"].endswith(".h"):
                raise Refusal(f"{n}: an export is defined in a .c file, not in {home['path']}")
        if not self.count:
            raise Refusal("nothing moves")
        self._place_free_comments()
        self._between()

    def _between(self):
        """Note each function the manifest does not name that stands between two that move."""
        fns = [(r[-1].names[0], t) for r, t in zip(self.runs, self.target) if r[-1].kind == "func"]
        idx = [i for i, (_, t) in enumerate(fns) if t]
        stay = [n for a, b in zip(idx, idx[1:]) if b - a <= 4 for n, _ in fns[a + 1:b]]
        if stay:
            self.notes.append(f"stay in {self.source}, between functions that move: {', '.join(stay)}")

    def _check_new_names(self):
        """Refuse a new name that some tracked C file already uses."""
        for old, new in self.names.items():
            hits = [p for p in self.tree.grep(new) if p.endswith((".c", ".cpp", ".h"))
                    and re.search(r"\b%s\b" % re.escape(new), self.tree.read(p) or "")]
            if hits:
                raise Refusal(f"{old} cannot become {new}: the name is in {hits[:3]}")

    def _cut(self):
        """Move each run's text out: into its target's list, its export's prototype, or away."""
        self.kept, self.taken = [], {f["path"]: [] for f in self.m["file"]}
        last = {}                       # target -> the index of the run it took last
        gap, cut = 0, False
        for i, (r, target) in enumerate(zip(self.runs, self.target)):
            blank = r[0].blank
            gap, cut = (max(gap, blank), cut) if cut else (blank, False)
            c = r[-1]
            comments = "".join("\n" * (x.blank if j else 0) + x.text for j, x in enumerate(r[:-1]))
            body = "\n" * (c.blank if comments else 0) + c.text
            if (c.kind == "proto" and self._drops(c)) or self._tentative(i, c):
                if comments:
                    raise Refusal(f"line {c.line}: the comment on a declaration of {c.names[0]} would be "
                                  "lost; move it to the definition in the commit before")
                self.count["declarations dropped"] += 1
                cut = True
                continue
            if c.kind == "proto":
                target = self._proto_home(c)
                self.count["declarations moved"] += target is not None
            if any(n in self.exports for _, n in c.keys()):
                comments, body = self._export(c, comments, body)
            if target is None:
                self.kept.append((gap, comments + body))
                gap, cut = 0, False
                continue
            self.count["comments"] += len(r) - 1 + (c.kind == "comment")
            at = self.taken[target]
            near = last.get(target) == i - 1
            at.append(((blank if near else max(blank, 1)) if at else 0, comments + body))
            last[target] = i
            cut = True
        self._edges()

    def _drops(self, c):
        """Return whether a declaration is replaced by the header's."""
        if len(c.names) != 1:
            if any(n in self.exports or n in self.moved_to for n in c.names):
                raise Refusal(f"line {c.line}: one line declares {c.names}, not all of which move")
            return False
        return c.names[0] in self.exports and " static " in f" {c.text}"

    def _tentative(self, i, c):
        """Return whether a chunk is an exported variable's tentative definition, its full one standing elsewhere."""
        if c.kind != "var" or not set(c.names) & set(self.exports):
            return False
        same = [j for j, r in enumerate(self.runs) if r[-1].kind == "var" and r[-1].names == c.names]
        full = [j for j in same if "=" in {t.text for t in ct.code(ct.lex(self.runs[j][-1].text))}]
        return i != (full or same)[-1]

    def _proto_home(self, c):
        """Return the file a moved function's own declaration follows it to."""
        home = self.moved_to.get(c.names[0]) if c.names else None
        return home if home != self.source and " static " in f" {c.text}" else None

    def _place_free_comments(self):
        """Give a comment that stands alone the target of the code on both its sides, or the manifest's."""
        asked = {t: f["path"] for f in self.m["file"] for t in f.get("comments", [])}
        used = Counter()
        code = [t if r[-1].kind != "comment" else "?" for r, t in zip(self.runs, self.target)]
        for i, r in enumerate(self.runs):
            if r[-1].kind != "comment":
                continue
            hit = [t for t in asked if t in r[-1].text]
            if hit:
                used[hit[0]] += 1
                self.target[i] = asked[hit[0]]
                continue
            up = next((t for t in reversed(code[:i]) if t != "?"), None)
            down = next((t for t in code[i + 1:] if t != "?"), None)
            if up == down:
                self.target[i] = up
            elif up or down:
                self.notes.append(f"the comment at line {r[-1].line} stands at the edge of the moved code and stays")
        bad = [t for t in asked if used[t] != 1]
        if bad and not self.partial:
            raise Refusal(f"comments: each must name one free comment: {bad}")

    def _edges(self):
        """Note a comment that moves away from the line below it."""
        split = []
        for i, r in enumerate(self.runs):
            if len(r) < 2 or not r[-1].names:
                continue
            j = i + 1
            while j < len(self.runs) and not self.runs[j][0].blank and len(self.runs[j]) == 1:
                if self.target[j] != self.target[i] and self.runs[j][0].kind != "comment":
                    split.append(r[-1].names[0])
                    break
                j += 1
        if split:
            self.notes.append("a comment may also speak of a line below it that goes elsewhere: "
                              + ", ".join(split))

    def _export(self, c, comments, body):
        """Give one definition external linkage and its header the declaration; return (comments, body)."""
        if c.kind == "cond" or len(c.names) != 1:
            raise Refusal(f"line {c.line}: an export stands alone, not in a conditional region or a list")
        n = c.names[0]
        e = self.exports[n]
        plain, doc = split_doc(comments)
        if c.kind == "func":
            cut = head_end(body)
            sig, rest = drop_static(body[:cut]), body[cut:]
            owed = owed_tags(doc, sig)
            if owed:
                raise Refusal(f"{n}: its declaration needs {', '.join(owed)}, written at the "
                              "definition in the commit before")
            if n in self.names:
                sig = shift_lines(ct.rename(sig, {n: self.names[n]}), len(self.names[n]) - len(n))
            self.protos.setdefault(e["header"], []).append(doc + sig.strip() + ";\n")
            self.count["functions exported"] += 1
            return plain, sig + rest
        elems = ct.flatten(ct.code(ct.lex(body)))
        if any(isinstance(x, tuple) and x[0] == "{" and not any(ct._is(y, "=") for y in elems[:i])
               for i, x in enumerate(elems)):
            raise Refusal(f"{n}: its type has no name; give it one in the commit before")
        new = drop_static(body)
        depth, stop = 0, None
        for t in ct.lex(new):
            depth += (t.text in "([{") - (t.text in ")]}") if t.kind == "p" else 0
            if depth == 0 and t.kind == "p" and t.text in "=;":
                stop = t.start
                break
        lead = plain + doc
        self.protos.setdefault(e["header"], []).append(lead + "extern " + new[:stop].strip() + ";\n")
        self.count["variables exported"] += 1
        return "", new

    def _write_targets(self):
        """Write each target file: a new one from its entry, an existing one with the code added at its end."""
        for f in self.m["file"]:
            path = f["path"]
            parts = self.taken[path]
            body = "".join(("\n" * b) + t for b, t in parts)
            protos = "\n".join(self.protos.pop(path, []))
            body = "\n".join(x for x in (body, protos) if x)
            body = ct.rename(body, self.names)
            includes = list(f.get("includes", []))
            if f.get("header"):
                includes.insert(0, '"%s"' % os.path.relpath(f["header"], os.path.dirname(path)))
            old = self.tree.read(path)
            if old is None:
                self.out[path] = new_file(path, f.get("comment", ""), includes, body)
                self.count["files created"] += 1
            else:
                self.out[path] = add_to_file(path, old, includes, body)
                self.count["files extended"] += 1
        if self.protos:
            raise Refusal(f"an export's header is no [[file]] of the manifest: {sorted(self.protos)}")

    def _write_source(self):
        text = "".join("\n" * b + t for b, t in self.kept)
        text = ct.rename(text, self.names)
        lines = ""
        for f in self.m["file"]:
            if f["path"].endswith(".h") and f.get("include_in_source", True):
                rel = os.path.relpath(f["path"], os.path.dirname(self.source))
                if f'#include "{rel}"' not in text:
                    lines += f'#include "{rel}"\n'
        if lines:
            at = re.search(r'^#include\s+["<]%s[">].*\n' % re.escape(self.m.get("include_after", "")),
                           text, re.M)
            if not at or at.group().count("/*") != at.group().count("*/"):
                raise Refusal(f"include_after: no one-line #include of {self.m.get('include_after')!r} in {self.source}")
            text = text[:at.end()] + lines + text[at.end():]
        self.out[self.source] = text

    def _cmake(self):
        """Add each new .c file to the source list, below the source file's line."""
        path = self.m.get("cmake")
        new = [f["path"] for f in self.m["file"] if f["path"].endswith(".c") and self.tree.read(f["path"]) is None]
        if not new:
            return
        if not path:
            raise Refusal("manifest: a new .c file needs `cmake`")
        base = os.path.dirname(path)
        lines = self.tree.read(path).splitlines(keepends=True)
        for p in new:
            rel = os.path.relpath(p, base)
            src = os.path.relpath(self.source, base)
            at = [i for i, ln in enumerate(lines) if ln.strip() == src]
            if len(at) != 1:
                raise Refusal(f"{path}: {src} stands on {len(at)} lines of its own, not one")
            i = at[0] + 1
            while i < len(lines) and lines[i].strip().startswith(os.path.dirname(rel) + "/") \
                    and lines[i].strip() < rel and os.path.dirname(rel) != os.path.dirname(src):
                i += 1
            pad = lines[at[0]][:len(lines[at[0]]) - len(lines[at[0]].lstrip())]
            lines.insert(i, f"{pad}{rel}\n")
            self.count["cmake lines"] += 1
        self.out[path] = "".join(lines)

    # -- patches ----------------------------------------------------------

    def _patches(self):
        """Let each hunk of a patch under tests/ follow the lines it changes."""
        for path in self.tree.grep(self.source):
            if not path.endswith((".patch", ".diff")) or path.startswith("scripts/split/"):
                continue
            if not path.startswith("tests/"):
                self.notes.append(f"{path} patches {self.source} and is left alone")
                continue
            old = self.tree.read(path)
            try:
                new = self._patch(path, old)
            except Refusal as e:
                if not self.partial:
                    raise
                self.notes.append(f"left alone: {e}")
                continue
            if new != old:
                self.out[path] = new
                self.count["patches rewritten"] += 1

    def _patch(self, path, text):
        head, sections = parse_patch(text)
        done = []
        for a, b, hunks in sections:
            if b != "b/" + self.source:
                done.append((a, b, hunks))
                continue
            went = {}
            for h in hunks:
                home, nh = self._hunk(path, h)
                went.setdefault(home, []).append(nh)
            if list(went) == [self.source]:
                done.append((a, b, hunks))
                continue
            if len(went) > 1:
                self.notes.append(f"{path} now patches {len(went)} files: {', '.join(went)}")
            done += [("a/" + p, "b/" + p, hs) for p, hs in went.items()]
        return head + "".join(f"--- {a}\n+++ {b}\n" + "".join(h.text() for h in hs) for a, b, hs in done)

    def _hunk(self, path, h):
        """Return the file a hunk's lines stand in after the move and the hunk as it reads there."""
        if find_block(self.before, h.old(), h.line) is None:
            raise Refusal(f"{path}: the hunk at line {h.line} does not apply before the move")
        moved = h.mapped(lambda ln: ct.rename(ln, self.names))
        for p in [self.source] + [f["path"] for f in self.m["file"]]:
            for cand in (moved, moved.mapped(lambda ln: re.sub(r"^static ", "", ln))):
                at = find_block(self.out[p], cand.old(), h.line)
                if at is not None:
                    cand.line = h.line if p == self.source else at
                    return p, cand
        raise Refusal(f"{path}: the hunk at line {h.line} crosses the edge of the moved code; "
                      "cut its context in the commit before")

    # -- other files ------------------------------------------------------

    def _mentions(self):
        """Give the new file's name to each mention of a moved name beside the source file's."""
        base = os.path.basename(self.source)
        gone = {n: p for n, p in self.moved_to.items() if p != self.source}
        alt = "|".join(sorted(map(re.escape, gone), key=len, reverse=True))
        gap = r"(?:[ \t]*\n[ \t]*(?:\*|//|#|;)?)?[ \t]*"
        q = r"[`'\"]?"
        path = r"(?P<dir>(?:%s/)?)%s" % (re.escape(os.path.dirname(self.source)), re.escape(base))
        after = re.compile(r"%s(?P<mid>%s(?:'s|:|,)?%s%s)(?P<name>%s)\b" % (path, q, gap, q, alt))
        before = re.compile(r"\b(?P<name>%s)(?P<mid>(?:\(\))?%s,?%s(?:(?:in|of|from)\b%s)?\(?%s)%s" %
                            (alt, q, gap, gap, q, path))
        loose = re.compile(r"\b(?:%s)\b" % alt)
        for p in sorted(set(self.tree.grep(base)) | set(self.out)):
            if p.startswith(UNTOUCHED) or p.endswith((".patch", ".diff")):
                continue
            text = self.out.get(p) or self.tree.read(p)
            if base not in text:
                continue

            def new_path(m):
                to = gone[m["name"]]
                return m["dir"] and to or os.path.basename(to)
            new, a = after.subn(lambda m: new_path(m) + m["mid"] + self.names.get(m["name"], m["name"]), text)
            new, b = before.subn(lambda m: self.names.get(m["name"], m["name"]) + m["mid"] + new_path(m), new)
            if a + b:
                self.out[p] = new
                self.count["mentions rewritten"] += a + b
            if p != self.source and p not in self.taken:
                left = [i for i, ln in enumerate(new.split("\n"), 1) if loose.search(ln)
                        and base in "\n".join(new.split("\n")[max(0, i - 3):i + 2])]
                if left:
                    self.notes.append(f"{p}:{left} names moved code near {base}, unchanged")

    def _rename_in(self):
        """Rename whole words in the files the manifest lists, and name the other files that hold an old name."""
        words = {**self.names}
        for p in self.m.get("rename_in", []):
            text = self.out.get(p) or self.tree.read(p)
            if text is None:
                raise Refusal(f"rename_in: {p} is not in the tree")
            for old, new in words.items():
                text, n = re.subn(r"\b%s\b" % re.escape(old), new, text)
                self.count["words renamed elsewhere"] += n
            self.out[p] = text
        for old in words:
            hits = [p for p in self.tree.grep(old) if p not in self.out and not p.startswith(UNTOUCHED)
                    and re.search(r"\b%s\b" % re.escape(old), self.tree.read(p) or "")]
            if hits:
                self.notes.append(f"{old} also stands in {', '.join(hits)}, unchanged")

    def report(self):
        """Return the printed account of the move."""
        order = [f"{v} {k}" for k, v in sorted(self.count.items())]
        lines = [f"move: {self.source} -> {', '.join(f['path'] for f in self.m['file'])}",
                 "  moved: " + ", ".join(order)]
        for p in sorted(self.out):
            old = self.tree.read(p)
            lines.append(f"  {'new ' if old is None else ''}{p}: "
                         f"{0 if old is None else old.count(chr(10))} -> {self.out[p].count(chr(10))} lines")
        return "\n".join(lines + ["  note: " + n for n in self.notes])


def new_file(path, comment, includes, body):
    """Return a new file's text."""
    inc = "".join(f"#include {i}\n" if i else "\n" for i in includes)
    top = comment.strip("\n") + "\n" if comment.strip() else ""
    if not top:
        raise Refusal(f"{path}: a new file needs its opening `comment`")
    if path.endswith(".h"):
        g = guard(path)
        parts = [f"{top}#ifndef {g}\n#define {g}\n", inc, body, f"#endif /* {g} */\n"]
    else:
        parts = [top, inc, body]
    return "\n".join(p for p in parts if p)


def guard(path):
    """Return a header's include guard."""
    return "OPENPETE_" + re.sub(r"\W", "_", os.path.basename(path)).upper()


def add_to_file(path, old, includes, body):
    """Return an existing file with the missing includes and the code added at its end."""
    have = set(re.findall(r'^#include\s+(["<][^">]+[">])', old, re.M))
    add = "".join(f"#include {i}\n" for i in includes if i and i.split(" ")[0] not in have)
    if add:
        at = [m.end() for m in re.finditer(r"^#include .*\n", old, re.M)]
        if not at:
            raise Refusal(f"{path}: no #include to add one after")
        old = old[:at[-1]] + add + old[at[-1]:]
    if path.endswith(".h"):
        at = old.rfind("#endif")
        return old[:at] + body + "\n" + old[at:]
    return old + "\n" + body


class Hunk:
    """One hunk of a unified diff."""

    def __init__(self, line, tail, lines, shift=0):
        self.line, self.tail, self.lines, self.shift = line, tail, lines, shift

    def old(self):
        """Return the lines the hunk expects, joined."""
        return "".join(ln[1:] for ln in self.lines if ln[0] in " -")

    def mapped(self, fn):
        """Return a copy with fn applied to the text of every line."""
        return Hunk(self.line, self.tail, [ln[0] + fn(ln[1:]) for ln in self.lines], self.shift)

    def text(self):
        """Return the hunk's text."""
        a = sum(ln[0] in " -" for ln in self.lines)
        b = sum(ln[0] in " +" for ln in self.lines)
        return f"@@ -{self.line},{a} +{self.line + self.shift},{b} @@{self.tail}\n" + "".join(self.lines)


def parse_patch(text):
    """Return (description, [(a path, b path, [Hunk])])."""
    lines = text.splitlines(keepends=True)
    head, sections, i = "", [], 0
    while i < len(lines):
        ln = lines[i]
        m = HUNK.match(ln.rstrip("\n"))
        if ln.startswith("--- ") and i + 1 < len(lines) and lines[i + 1].startswith("+++ "):
            sections.append((ln[4:].strip(), lines[i + 1][4:].strip(), []))
            i += 2
        elif m and sections:
            body, i = [], i + 1
            while i < len(lines) and lines[i][:1] in (" ", "-", "+") and not lines[i].startswith("--- "):
                body.append(lines[i])
                i += 1
            a, b = int(m.group(1)), int(m.group(2))
            sections[-1][2].append(Hunk(a, m.group(3), body, b - a))
        elif sections:
            i += 1
        else:
            head += ln
            i += 1
    return head, sections


def find_block(text, block, near):
    """Return the 1-based line at which block stands nearest to line near, or None."""
    at, found = -1, []
    while (at := text.find(block, at + 1)) >= 0:
        if at == 0 or text[at - 1] == "\n":
            found.append(text.count("\n", 0, at) + 1)
    return min(found, key=lambda n: abs(n - near)) if found and block else None


# --------------------------------------------------------------------------
# Trees and branches
# --------------------------------------------------------------------------

def moved_tree(root, rev, manifest, partial=False, steps=None):
    """Return (tree id, Move) of the move applied to a revision, without touching a work tree."""
    mv = Move(manifest, Tree(root, rev), partial, steps)
    out = mv.run()
    with tempfile.TemporaryDirectory() as d:
        env = {"GIT_INDEX_FILE": os.path.join(d, "index")}
        git(root, "read-tree", rev, env=env)
        for p, text in out.items():
            blob = git(root, "hash-object", "-w", "--stdin", data=text.encode()).decode().strip()
            mode = git(root, "ls-files", "-s", "--", p, env=env).decode()[:6] or "100644"
            git(root, "update-index", "--add", "--cacheinfo", f"{mode},{blob},{p}", env=env)
        return git(root, "write-tree", env=env).decode().strip(), mv


def commit_as(root, tree, parent, like):
    """Commit tree on parent with the author, date and message of commit like."""
    who = git(root, "show", "-s", "--format=%an%x00%ae%x00%ad", like).decode().strip().split("\0")
    env = dict(zip(("GIT_AUTHOR_NAME", "GIT_AUTHOR_EMAIL", "GIT_AUTHOR_DATE"), who))
    msg = git(root, "show", "-s", "--format=%B", like)
    return git(root, "commit-tree", tree, "-p", parent, "-F", "-", data=msg, env=env).decode().strip()


def rebase(root, manifest, move, tip, steps=None):
    """Carry the commits of tip over the commit move; return (new tip, report lines).

    An ordinary rebase takes them to the move's parent, the tree the manifest
    was written for; a conflict there is one between the branch and other
    work, in the files as the branch knows them. The move is then applied to
    that parent and to each commit's own tree, and the commits between those
    trees are rebased from the moved parent onto the move, which carries the
    hook's ledgers. The work tree of root ends detached at the new tip. Its
    tree must equal the move applied to the branch's own, the ledgers apart.
    """
    def rev(name):
        return git(root, "rev-parse", f"{name}^{{commit}}").decode().strip()
    move, tip, parent = rev(move), rev(tip), rev(f"{move}^")
    base = git(root, "merge-base", tip, move).decode().strip()
    if base == move:
        raise Refusal(f"{tip[:10]} already stands on the move")
    if git(root, "rev-list", "--merges", f"{base}..{tip}").strip():
        raise Refusal("the branch holds a merge commit; linearise it first")
    lines = []
    if base != parent:
        try:
            git(root, "rebase", "--onto", parent, base, tip)
        except Refusal as e:
            raise Refusal(f"{e}\nThe branch conflicts with work that landed before the move. Resolve it, "
                          "`git rebase --continue`, and run this again with HEAD as TIP")
        tip = rev("HEAD")
        lines.append(f"rebased onto the move's parent {parent[:10]}: {tip[:10]}")
    commits = git(root, "rev-list", "--reverse", f"{parent}..{tip}").decode().split()
    if not commits:
        raise Refusal(f"{tip[:10]} has no commit of its own")
    tree, mv = moved_tree(root, parent, manifest, steps=steps)
    at = moved_parent = commit_as(root, tree, parent, move)
    known = set(mv.notes)
    for c in commits:
        tree, mv = moved_tree(root, c, manifest, partial=True, steps=steps)
        new = commit_as(root, tree, at, c)
        stat = git(root, "diff", "--shortstat", at, new).decode().strip()
        lines.append(f"  {c[:10]}: {git(root, 'show', '-s', '--format=%s', c).decode().strip()}: {stat}")
        lines += [f"    {n}" for n in mv.notes if n not in known]
        at = new
    git(root, "rebase", "--onto", move, moved_parent, at)
    new = rev("HEAD")
    differ = [p for p in git(root, "diff", "--name-only", tree, new).decode().split("\n") if p]
    bad = [p for p in differ if p not in HOOK_WRITTEN]
    if bad:
        raise Refusal(f"the rebased tree {new} differs from the move applied to the branch: {bad}")
    lines.append(f"{len(commits)} commit(s) stand on the move, tip {new}; the tree equals the move applied to "
                 "the branch's own tree" + (f"; hook-written, not compared: {', '.join(differ)}" if differ else ""))
    return new, lines


def main(argv):
    """Run one command; return the exit status."""
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("command", choices=("plan", "apply", "rebase"))
    ap.add_argument("manifest")
    ap.add_argument("tip", nargs="?")
    ap.add_argument("--rev")
    ap.add_argument("--onto")
    ap.add_argument("--partial", action="store_true")
    ap.add_argument("--without-step", action="append", default=[], metavar="NAME")
    ap.add_argument("--steps", default=STEPS, help="another list of last steps")
    ap.add_argument("--moves", help="write the moved names to this file")
    ap.add_argument("--renames", help="write the renames to this file")
    ap.add_argument("--root", default=".")
    a = ap.parse_intermixed_args(argv)
    root = git(a.root, "rev-parse", "--show-toplevel").decode().strip()
    try:
        with open(a.manifest, encoding="utf-8") as f:
            manifest = load_manifest(f.read())
        steps = Steps(a.steps, a.without_step)
        if a.command == "rebase":
            if not a.onto or not a.tip:
                ap.error("rebase needs --onto MOVE and TIP")
            print("\n".join(rebase(root, manifest, a.onto, a.tip, steps)[1]))
            return 0
        mv = Move(manifest, Tree(root, a.rev), a.partial, steps)
        out = mv.run()
        print(mv.report())
        for path, text in ((a.moves, mv.moves_text()), (a.renames, mv.renames_text())):
            if path:
                write_file(os.path.abspath(path), text)
        if a.command == "apply":
            for p, text in out.items():
                write_file(os.path.join(root, p), text)
        return 0
    except (Refusal, ct.SplitError) as e:
        print(f"move_code: REFUSED: {e}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
