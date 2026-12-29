"""The per-TU result cache of the thread-role fence (thread_roles.py), shared
by every checkout of this machine.

An entry holds the result of one (source, flags) analysis under a key over
what that analysis reads:
  - the fence's own files, clang-19 and libclang 14 (version, and the file's
    size and times), the Python that wrote the entry, and the environment
    variables both compilers take search paths from;
  - the flags and the compile directory;
  - the preprocessed text under the flags of the analysis (`clang-19 -E`), so
    that the outcome of every conditional, `__has_include` too, is in the key;
  - the ordered list of the files that pass opened, each with the hash of its
    whole content: a header found at another place, or a new one that shadows
    an old one, is another list, and the text a macro or a comment hides from
    the preprocessed output is in the hashes;
  - the tables and tree-wide names of the roles header and the annotations
    that the analysis looks up, and, for check 2, the scan plan with the
    hunks of the files in the list.

A result is stored only when
  - it carries no refusal and no parse failure, so a refusal always comes from
    an analysis in the tree it names;
  - the key, taken again after the analysis, is the same, and so are the size
    and times of every listed file, of its directory and of every include
    directory: an edit, a new header or a deleted one during the analysis is
    seen, one that was undone too;
  - libclang 14 opened no file of the checkout that clang-19 did not, and no
    listed file outside third_party/ names a clang version macro, by which the
    two compilers could take different branches. SDL_begin_code.h, which a
    quarter of the sources open, asks for versions older than both; a test in
    third_party/ that splits them is left to the run without the cache;
  - it spells no path relative to the checkout that leaves it (its `../` count
    is the checkout's own).

The key does not hold, and a run without the cache judges:
  - the length of the checkout's path, which a source can ask of __FILE__: the
    path is a placeholder in the key and in the entry, and a reader gets its
    own back;
  - a module's byte code that is older than its source and carries the same
    size and time;
  - a compiler's shared library, or a system header only libclang opens,
    exchanged under the same version text and driver;
  - a header that comes and goes during one analysis in a directory that is no
    include directory and holds no listed file.

An entry is written to a temporary file and renamed, and opens with the
SHA-256 of the rest; one that is cut, damaged or holds another key is a miss
and is written again. After a run that stored entries the directory is cut to
LIMIT_BYTES, the entries longest unused first.
"""
import fcntl
import hashlib
import marshal
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
import zlib

import ratchet_lib as lib
from ratchet_lib import signature

ENV = "OPENPETE_THREAD_ROLES_CACHE"
LIMIT_BYTES = 512 << 20
KEEP_BYTES = LIMIT_BYTES * 3 // 4       # what a cut leaves
STALE_TMP_S = 3600
MAGIC = b"openpete-thread-roles 1\n"
SUFFIX = ".entry"
PLACE = "\0root\0"       # stands for the checkout's path
VERSION_MACRO = re.compile(rb"__clang_(?:major|minor|patchlevel|version)__")
INCLUDE_DIR = ("-I", "-isystem", "-iquote", "-idirafter")
SEARCH_ENV = ("CPATH", "C_INCLUDE_PATH", "CPLUS_INCLUDE_PATH", "SDKROOT", "COMPILER_PATH",
              "GCC_EXEC_PREFIX", "CCC_OVERRIDE_OPTIONS", "SOURCE_DATE_EPOCH")
# The ctx members the analysis looks names up in; the walk's name pattern is
# not one, since it decides only whether a TU is walked, which the key holds.
CTX_NAMES = ("rows", "accessors", "escapes", "sealed", "sealed_files", "writer_names",
             "slot_names", "no_rewrite")


def directory():
    """-> the cache directory, or None when the cache is off."""
    v = os.environ.get(ENV, "")
    if v == "0":
        return None
    # Absolute: libclang moves the process to the directory of each entry.
    return os.path.abspath(v or os.path.join(os.environ.get("XDG_CACHE_HOME") or os.path.expanduser("~/.cache"),
                                             "openpete-thread-roles"))


def canon(o):
    """-> a text of plain data that is the same in every process: sets and
    dicts in sorted order, each container and scalar marked by its type."""
    if isinstance(o, dict):
        return "{%s}" % ",".join(sorted("%s:%s" % (canon(k), canon(v)) for k, v in o.items()))
    if isinstance(o, (set, frozenset)):
        return "<%s>" % ",".join(sorted(map(canon, o)))
    if isinstance(o, (list, tuple)):
        return "(%s)" % ",".join(map(canon, o))
    if o is None or isinstance(o, (str, int, bool)):
        return repr(o)
    raise TypeError("no canonical text for %r" % type(o))


def digest(*parts):
    h = hashlib.sha256()
    for p in parts:
        b = p if isinstance(p, bytes) else p.encode("utf-8", "surrogateescape")
        h.update(b"%d:" % len(b))
        h.update(b)
    return h.hexdigest()


_READ = {}          # path -> (signature, content hash, names a version macro)
SETTLED_NS = 100_000_000


def read(path, root_b=None):
    """-> (signature, content hash, whether it names a clang version macro) of
    a file; the hash is over the placeholder where the file spells the
    checkout's path (root_b, one per process: a generated header names its
    source there). It is read again when its signature changed, and when it
    was written so shortly before the last read that a later write could carry
    the same times."""
    sig = signature(path)
    held = _READ.get(path)
    if held is None or held[0] != sig:
        now = time.time_ns()
        with open(path, "rb") as fh:
            raw = fh.read()
        text = root_b.sub(PLACE.encode(), raw) if root_b else raw
        held = (sig, hashlib.sha256(text).hexdigest(), VERSION_MACRO.search(raw) is not None)
        if max(sig[-2:]) < now - SETTLED_NS:
            _READ[path] = held
    return held


def run_base(ctx, clangs, libclang, loaded):
    """-> the part of the key every TU of a run shares. clangs: the compiler
    commands; libclang: the library's path; loaded: {path: signature} of the
    fence's modules as this process loaded them. None when one is another
    file by now: the code that runs is then not the code in the file."""
    code = [read(f)[1] for f in loaded]
    if any(signature(f) != s for f, s in loaded.items()):
        return None
    tools = []
    for c in clangs:
        p = subprocess.run([c, "--version"], capture_output=True, text=True)
        exe = shutil.which(c)
        tools.append((c, p.stdout, signature(os.path.realpath(exe)) if exe else None))
    tools.append((lib.libclang_version(), signature(os.path.realpath(libclang))))
    return digest(canon(tools), sys.version, canon(code),
                  canon([(v, os.environ.get(v)) for v in SEARCH_ENV]),
                  canon([ctx[n] for n in CTX_NAMES]))


class Key:
    """The key of one TU. `ok` is False for one that is not cached: it does
    not preprocess, or a file of the port's own names a clang version macro.
    `state` tells the files and directories it was made of from what they
    become; it is no part of the key."""

    def __init__(self, ctx, rel, cmd, flags, directory, extra):
        self.args = (ctx, rel, cmd, flags, directory, extra)
        self.root = ctx["root"]
        root = re.escape(self.root)
        self.root_re = re.compile(root + r"(?![\w.+-])")
        root_b = re.compile(root.encode() + rb"(?![\w.+-])")
        self.ok = False
        fd, mf = tempfile.mkstemp(dir=ctx["tmp"], suffix=".d")
        os.close(fd)
        p = subprocess.run(cmd + ["-E", "-MD", "-MF", mf, "-MT", "x", "-o", "-",
                                  os.path.join(self.root, rel)], cwd=directory, capture_output=True)
        if p.returncode != 0:
            return
        with open(mf, errors="surrogateescape") as fh:
            self.deps = lib.parse_make_deps(fh.read(), directory)
        os.unlink(mf)
        if os.path.normpath(os.path.join(self.root, rel)) not in self.deps:
            return
        try:
            files = {d: read(d, root_b) for d in self.deps}
            self.state = {d: r[0] for d, r in files.items()}
            for d in {os.path.dirname(d) for d in files} | include_dirs(flags, directory):
                self.state[d] = signature(d) if os.path.isdir(d) else None
        except OSError:
            return
        self.base = digest(ctx["cache_base"], rel, self.place(directory),
                           canon([self.place(f) for f in flags]), canon(extra),
                           root_b.sub(PLACE.encode(), p.stdout),
                           canon([(self.place(d), files[d][1]) for d in self.deps]))
        self.ok = not any(r[2] and self.inside(d) and not self.inside(d, "third_party")
                          for d, r in files.items())

    def inside(self, path, part=""):
        """Whether a path is in the checkout, or in a part of it."""
        return path.startswith(os.path.join(self.root, part, ""))

    def place(self, text):
        """-> text with the checkout's path as the placeholder."""
        return self.root_re.sub(PLACE, text)

    def here(self, text):
        """place's inverse in this checkout."""
        return text.replace(PLACE, self.root)

    def covers(self, opened):
        """Whether the list holds every file of the checkout among opened, the
        names libclang gives the files it read."""
        paths = {os.path.normpath(os.path.join(self.args[4], p)) for p in opened}
        return not any(self.inside(p) for p in paths.difference(self.deps))

    def still_holds(self):
        """Whether the key and the state, taken again, are the same."""
        now = Key(*self.args)
        return now.ok and (now.base, now.state) == (self.base, self.state)

    def part(self, *what):
        return digest(self.base, canon(what))

    def scan_part(self, plan):
        """The key of check 2's scan: the plan, with the hunks of the files
        this TU opened."""
        rels = {os.path.relpath(p, self.root) for p in self.deps}
        return self.part("scan", {r: h for r, h in plan["hunks"].items() if r in rels},
                         {k: v for k, v in plan.items() if k not in ("hunks", "tus")})


def include_dirs(flags, directory):
    """-> the include directories a flag list names."""
    out = set()
    for i, f in enumerate(flags):
        if f in INCLUDE_DIR:
            out.update(flags[i + 1:i + 2])
        elif f.startswith("-I"):
            out.add(f[2:])
    return {os.path.normpath(os.path.join(directory, d)) for d in out}


def strings(o, fn):
    """-> plain data with fn applied to every string."""
    if isinstance(o, str):
        return fn(o)
    if isinstance(o, dict):
        return {strings(k, fn): strings(v, fn) for k, v in o.items()}
    if isinstance(o, (list, tuple, set, frozenset)):
        return type(o)(strings(x, fn) for x in o)
    return o


class NotPortable(Exception):
    """A result that holds for one checkout's place only."""


def portable(o, tu):
    """-> a result with the checkout's path as the placeholder. NotPortable
    for a string that starts with a path leaving the checkout, or that spells
    the checkout's path in a form the placeholder does not take."""
    def one(s):
        s = tu.place(s)
        if s.startswith("..") or tu.root in s:
            raise NotPortable(s)
        return s
    return strings(o, one)


def path_of(where, key):
    return os.path.join(where, key[:2], key + SUFFIX)


def load(where, key, tu):
    """-> the data stored under key, or None: absent, cut, damaged or stored
    under another key."""
    path = path_of(where, key)
    try:
        with open(path, "rb") as fh:
            raw = fh.read()
        n = len(MAGIC)
        if raw[:n] != MAGIC or hashlib.sha256(raw[n + 32:]).digest() != raw[n:n + 32]:
            return None
        body = zlib.decompress(raw[n + 32:])
        held, data = marshal.loads(body)
        if held != key:
            return None
        os.utime(path)
        return strings(data, tu.here) if PLACE.encode() in body else data
    except (OSError, ValueError, EOFError, TypeError, zlib.error):
        return None


def store(where, key, data):
    """Write an entry. -> its size, 0 when the directory cannot take it."""
    body = zlib.compress(marshal.dumps((key, data)), 1)
    path = path_of(where, key)
    tmp = None
    try:
        os.makedirs(os.path.dirname(path), exist_ok=True)
        fd, tmp = tempfile.mkstemp(dir=os.path.dirname(path), suffix=".tmp")
        with os.fdopen(fd, "wb") as fh:
            fh.write(MAGIC + hashlib.sha256(body).digest() + body)
        os.replace(tmp, path)
        return len(body)
    except OSError:
        if tmp and os.path.exists(tmp):
            os.unlink(tmp)
        return 0


def cut(where, limit=None, keep=None):
    """Drop the entries longest unused once the directory holds more than
    limit bytes, down to keep, and temporary files a dead writer left. One
    process cuts at a time; another skips. -> the entries dropped."""
    limit = LIMIT_BYTES if limit is None else limit
    keep = KEEP_BYTES if keep is None else keep
    dropped = 0
    try:
        with open(os.path.join(where, "cut.lock"), "w") as lock:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
            held, total = [], 0
            for d, _, names in os.walk(where):
                for name in names:
                    p = os.path.join(d, name)
                    try:
                        st = os.stat(p)
                        if name.endswith(".tmp") and st.st_mtime < time.time() - STALE_TMP_S:
                            os.unlink(p)
                    except OSError:
                        continue
                    if name.endswith(SUFFIX):
                        held.append((st.st_mtime_ns, st.st_size, p))
                        total += st.st_size
            if total <= limit:
                return 0
            for _, size, p in sorted(held):
                if total <= keep:
                    break
                try:
                    os.unlink(p)
                except OSError:
                    continue
                total -= size
                dropped += 1
    except OSError:
        pass
    return dropped
