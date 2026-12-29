#!/usr/bin/env python3
"""test_glslang_hash.py - the hash of glslang's sources (tools/gen_glslang_hash.py) on made-up trees.

A changed byte, a new file, a renamed one and a byte moved from one file to the
next change it; where the tree lies, a file outside the sources and the order
the file system lists do not. The generated file and its dependency list name
what was hashed.
"""
import os
import re
import subprocess
import sys
import tempfile

TOOL = os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../tools/gen_glslang_hash.py")
TREE = {"glslang/Scan.cpp": "scan", "glslang/Include/arc.h": "arc", "SPIRV/GlslangToSpv.cpp": "spv"}


def plant(root, tree):
    """Write a tree's files under a root."""
    for rel, text in tree.items():
        path = os.path.join(root, rel)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w", encoding="utf-8") as f:
            f.write(text)


def run(root, *args):
    """Run the tool on a root."""
    return subprocess.run([sys.executable, TOOL, root, *args], capture_output=True, text=True, check=False)


def main():
    """Run every check; the exit code is 1 when one fails."""
    failed = 0

    def check(ok, what):
        nonlocal failed
        print("PASS" if ok else "FAIL", what)
        failed += not ok

    with tempfile.TemporaryDirectory() as tmp:
        def digest(name, tree):
            plant(os.path.join(tmp, name), tree)
            return run(os.path.join(tmp, name)).stdout.strip()

        base = digest("base", TREE)
        check(re.fullmatch("[0-9a-f]{64}", base) is not None, "a hash of 64 digits")
        check(digest("again", dict(reversed(TREE.items()))) == base, "the same for the same tree elsewhere")
        check(digest("docs", {**TREE, "README.md": "x", "Test/a.cpp": "x", "glslang/x.md": "x"}) == base,
              "the same with other files beside the sources")
        others = {
            "a changed byte": {**TREE, "SPIRV/GlslangToSpv.cpp": "spw"},
            "a new source": {**TREE, "glslang/New.h": ""},
            "a renamed source": {("glslang/Skan.cpp" if k == "glslang/Scan.cpp" else k): v for k, v in TREE.items()},
            "a byte moved to the next file": {**TREE, "glslang/Include/arc.h": "ar", "glslang/Scan.cpp": "cscan"},
        }
        seen = {base}
        for i, (what, tree) in enumerate(others.items()):
            h = digest(f"other{i}", tree)
            check(len(h) == 64 and h not in seen, f"another for {what}")
            seen.add(h)
        out, dep = os.path.join(tmp, "h.c"), os.path.join(tmp, "h.d")
        r = run(os.path.join(tmp, "base"), "--out", out, "--depfile", dep)
        with open(out, encoding="utf-8") as f:
            check(r.returncode == 0 and f'"{base}"' in f.read(), "the generated file holds it")
        with open(dep, encoding="utf-8") as f:
            text = f.read()
        check(all(rel in text for rel in TREE), "the dependency list names each source")
        os.makedirs(os.path.join(tmp, "empty"))
        check(run(os.path.join(tmp, "empty")).returncode != 0, "a tree without sources is refused")
    print("test_glslang_hash:", "FAIL" if failed else "PASS")
    return int(failed != 0)


if __name__ == "__main__":
    sys.exit(main())
