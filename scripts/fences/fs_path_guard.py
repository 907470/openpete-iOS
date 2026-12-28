#!/usr/bin/env python3
"""Fence: a narrow string becomes a std::filesystem::path through op_fs_path only.

On Windows libstdc++ decodes the char argument of a std::filesystem::path
constructor in the C locale, one byte to one wide character, while every
narrow file call (fopen, the A functions) and every path the program holds
is in the active code page, UTF-8 under the executables' manifest. A path
built from such a string names another file as soon as it holds a character
outside ASCII. openpete_fs_path.h's op_fs_path decodes it in the active
code page.

The fence parses, with libclang, every tracked C++ source under core/ and
games/ whose text, or that of a header it includes from its own directory,
names std::filesystem, and refuses each call of a constructor or
member function of std::filesystem::path, implicit conversions included,
that takes a narrow string (char pointer or array, std::string,
std::string_view) other than an ASCII string literal. An iterator pair over
char counts as one. A source the database does not compile (the first-boot
build in a static configuration) is parsed under the flags of an entry of
core/launcher/. Code only Windows compiles is not seen.

core/host/fs_path.cpp is the one exemption: it holds op_fs_path.

Run:
  python3 scripts/fences/fs_path_guard.py check [--root R] [--db compile_commands.json]
  python3 scripts/fences/fs_path_guard.py hook     # git pre-commit: runs when a staged C++ file names std::filesystem
Exit: 0 clean, 66 a refusal, 64 an input (database, libclang) is missing or no path call was seen.

rumble-guard: no-launch, wslenv-guard: no-launch
"""
import argparse
import json
import os
import re
import subprocess
import sys

FENCES = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, FENCES)

import ratchet_lib as lib  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(FENCES))
SCOPE = ("core/", "games/")
EXEMPT = ("core/host/fs_path.cpp",)
CXX = (".cpp", ".cc", ".cxx")
HELPERS = ("op_fs_path", "op_fs_text")
NAMES_FS = re.compile(r"<filesystem>|\bfilesystem::")
INCLUDE = re.compile(r'^\s*#\s*include\s*"([^"]+)"', re.M)
NARROW = re.compile(r"^(char|std::(__cxx11::)?basic_string(_view)?<char\b.*|"
                    r"(__gnu_cxx::)?__normal_iterator<(const )?char ?\*.*)$")
BYTE_ESCAPE = re.compile(r"\\[xuU0-7]")
DB_DEFAULT = "build/linux-release/compile_commands.json"
DONOR = "core/launcher/"


def names_filesystem(path, seen=None):
    """@brief Tell whether a source, or a project header it includes, names std::filesystem."""
    seen = set() if seen is None else seen
    if path in seen or not os.path.isfile(path):
        return False
    seen.add(path)
    with open(path, encoding="utf-8", errors="replace") as f:
        text = f.read()
    if NAMES_FS.search(text):
        return True
    return any(names_filesystem(os.path.normpath(os.path.join(os.path.dirname(path), inc)), seen)
               for inc in INCLUDE.findall(text))


def narrow(ci, t):
    """@brief Tell whether a type is a narrow string or an iterator over char."""
    K = ci.TypeKind
    t = t.get_canonical()
    if t.kind in (K.LVALUEREFERENCE, K.RVALUEREFERENCE):
        t = t.get_pointee().get_canonical()
    if t.kind == K.POINTER:
        t = t.get_pointee().get_canonical()
    elif t.kind in (K.CONSTANTARRAY, K.INCOMPLETEARRAY, K.VARIABLEARRAY):
        t = t.element_type.get_canonical()
    elif t.kind not in (K.RECORD, K.ELABORATED, K.UNEXPOSED):
        return False
    return bool(NARROW.match(t.spelling.replace("const ", "").replace("volatile ", "")))


def ascii_literal(ci, c):
    """@brief Tell whether an argument is, under its implicit casts, an ASCII string literal."""
    K = ci.CursorKind
    while c.kind in (K.UNEXPOSED_EXPR, K.PAREN_EXPR):
        kids = list(c.get_children())
        if len(kids) != 1:
            return False
        c = kids[0]
    return c.kind == K.STRING_LITERAL and c.spelling.isascii() and not BYTE_ESCAPE.search(c.spelling)


def is_path_member(ci, ref):
    """@brief Tell whether a referenced declaration is a constructor or member function of std::filesystem::path."""
    K = ci.CursorKind
    if ref is None or ref.kind not in (K.CONSTRUCTOR, K.CXX_METHOD, K.FUNCTION_TEMPLATE):
        return False
    cls = ref.semantic_parent
    if cls is None or cls.spelling != "path":
        return False
    up = cls.semantic_parent
    while up is not None and up.spelling in ("__cxx11", ""):
        up = up.semantic_parent
    return up is not None and up.spelling == "filesystem"


def scan(root, rel, flags, seen):
    """@brief Scan one translation unit.

    @param root The repository root.
    @param rel The source, relative to it.
    @param flags Its compile flags.
    @param seen Path and helper calls counted so far, keyed by place; extended.
    @return [(file, line, column)], one per refused call."""
    ci = lib.libclang()
    tu = lib.parse_tu(os.path.join(root, rel), flags)
    bad = [d for d in tu.diagnostics if d.severity >= ci.Diagnostic.Error]
    if bad:
        raise lib.Refusal("%s does not parse: %s" % (rel, bad[0].spelling))
    out = []
    stack = [c for c in tu.cursor.get_children() if in_scope_file(root, c)]
    while stack:
        c = stack.pop()
        stack.extend(c.get_children())
        helper = c.spelling in HELPERS
        if c.kind != ci.CursorKind.CALL_EXPR or not (helper or is_path_member(ci, c.referenced)):
            continue
        at = (os.path.relpath(c.location.file.name, root), c.location.line, c.location.column)
        seen.add(at)
        if not helper and any(narrow(ci, a.type) and not ascii_literal(ci, a) for a in c.get_arguments() if a is not None):
            out.append(at)
    return out


def in_scope_file(root, cursor):
    """@brief Tell whether a cursor stands in a file under the fenced roots."""
    f = cursor.location.file
    if f is None:
        return False
    rel = os.path.relpath(os.path.normpath(f.name), root)
    return rel.startswith(SCOPE) and rel not in EXEMPT


def sources(root):
    """@brief List the C++ sources of the fenced roots that name std::filesystem, relative to the root."""
    names = subprocess.run(["git", "-C", root, "ls-files", "-co", "--exclude-standard", *SCOPE],
                           capture_output=True, text=True, check=True).stdout.split("\n")
    return sorted(n for n in names if n.endswith(CXX) and n not in EXEMPT and names_filesystem(os.path.join(root, n)))


def check(root, db):
    """@brief Scan the sources; print the refusals and the engagement.
    @return The exit code."""
    if not os.path.isfile(db):
        print("fs-path-guard: no compile database %s" % db, file=sys.stderr)
        return 64
    flags, donor = {}, None
    with open(db) as f:
        for e in json.load(f):
            rel = os.path.relpath(os.path.normpath(os.path.join(e["directory"], e["file"])), root)
            if rel.endswith(CXX) and rel.startswith(SCOPE):
                flags.setdefault(rel, lib.entry_flags(e))
                if rel.startswith(DONOR):
                    donor = donor or flags[rel]
    refused, seen, units = set(), set(), sources(root)
    for rel in units:
        use = flags.get(rel, donor)
        if use is None:
            raise lib.Refusal("the database holds no entry for %s and none of %s" % (rel, DONOR))
        refused.update(scan(root, rel, use, seen))
    for path, line, _col in sorted(refused):
        print("fs-path-guard: %s:%d: a narrow string becomes a std::filesystem::path in the C locale; "
              "pass it through op_fs_path (openpete_fs_path.h)" % (path, line))
    print("fs-path-guard: %d translation units, %d path calls, %d refused" % (len(units), len(seen), len(refused)))
    if refused:
        return 66
    return 0 if seen else 64


def staged_fs_sources(root):
    """@brief Tell whether the index changes a C++ file that names std::filesystem."""
    names = subprocess.run(["git", "-C", root, "diff", "--cached", "--name-only", "--diff-filter=d"],
                           capture_output=True, text=True, check=True).stdout.split("\n")
    return any(n.startswith(SCOPE) and n.endswith(CXX + (".h", ".hpp", ".inc")) and
               names_filesystem(os.path.join(root, n)) for n in names)


def main(argv):
    """@brief Dispatch check and hook; return the exit code."""
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("cmd", choices=("check", "hook"))
    ap.add_argument("--root", default=ROOT)
    ap.add_argument("--db")
    a = ap.parse_args(argv)
    root = os.path.abspath(a.root)
    if a.cmd == "hook" and not staged_fs_sources(root):
        return 0
    try:
        return check(root, a.db or os.path.join(root, DB_DEFAULT))
    except lib.Refusal as e:
        print("fs-path-guard: %s" % e, file=sys.stderr)
        return 64


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
