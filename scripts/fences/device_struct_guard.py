#!/usr/bin/env python3
"""Refuse a file under core/renderer/nr/ that names a member of s_nr outside the shared group.

  device_struct_guard.py ROOT

nr_device (nr_device.h) opens with the members several systems of the native renderer read. Those behind shared_full
are state of single systems: a file that names one joins two systems through the struct, and lists it in EXCEPTIONS
with the reason for as long as it has to. s_nr without a member, or its type, hands over every member and is refused.
A member that joins the shared group in the header is added to SHARED too. Exit 0, or 1 with each refusal.
"""
import pathlib
import re
import sys

NR = "core/renderer/nr"
SHARED = {"window", "dev", "vram_tex", "fs_quad_vb", "win_w", "win_h", "enabled", "headless", "scene_live"}
EXCEPTIONS = {}   # file name -> {member: why the file names it for now}


def code_of(text):
    """Blank out comments and string literals, keeping line breaks."""
    return re.sub(r'"(?:\\.|[^"\\\n])*"|/\*.*?\*/|//[^\n]*', lambda m: re.sub(r"[^\n]", " ", m[0]), text, flags=re.S)


def shared_group(header):
    """Return the names nr_device declares ahead of shared_full."""
    m = re.search(r"typedef struct \{([^{}]*;)[^;]*\bshared_full\b[^{}]*\} nr_device;", code_of(header))
    return set(re.findall(r"(\w+)\s*(?:\[[^]]*\]\s*)*[,;]", m[1])) if m else set()


def refusals(files, exceptions):
    """Return the refusals of {file name: text}, the header included."""
    group, used = shared_group(files["nr_device.h"]), set()
    bad = [] if group == SHARED else [f"nr_device.h: the shared group is {sorted(group)}, not SHARED"]
    for name, code in ((n, code_of(t)) for n, t in sorted(files.items()) if n != "nr_device.h"):
        for m in re.finditer(r"\bnr_device\b(?!\.h)|\bs_nr\b(?:\s*\.\s*(\w+))?", code):
            used.add((name, m[1]))
            if m[1] not in SHARED and m[1] not in exceptions.get(name, {}):
                bad.append(f"{name}:{code.count(chr(10), 0, m.start()) + 1}: `{m[0]}` reaches past the shared group")
    return bad + [f"{f}: the exception for {m} is unused" for f, e in exceptions.items() for m in e if (f, m) not in used]


if __name__ == "__main__":
    FILES = {p.name: p.read_text(encoding="utf-8") for p in pathlib.Path(sys.argv[1], NR).glob("*.[ch]")}
    BAD = refusals(FILES, EXCEPTIONS)
    print("\n".join(f"device-struct: REFUSED {NR}/{b}" for b in BAD) or f"device-struct: {len(FILES)} files, clean")
    sys.exit(bool(BAD))
