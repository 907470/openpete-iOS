#!/usr/bin/env python3
"""Tests for scripts/lib/state_file.py against the state file writer's source.

Reads core/record/savestate.c and checks that the module's header field
list, version table and card size are the writer's: a header field, a
version bump or a card layout change in the writer fails here until the
module follows it. A synthetic file then checks the section walk and a
section rewrite. No build or game runs:
sandbox-guard: no-launch, rumble-guard: no-launch, input-lock-guard: no-launch,
xvfb-guard: no-launch
"""
import os
import re
import struct
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", "..", ".."))
sys.path.insert(0, os.path.dirname(HERE))
import state_file as sf  # noqa: E402

WRITER = os.path.join(ROOT, "core", "record", "savestate.c")


def writer_source():
    """Returns the writer's source text."""
    with open(WRITER, encoding="utf-8") as f:
        return f.read()


def ident_source():
    """Returns the source text of the header's identity field."""
    with open(os.path.join(ROOT, "core", "record", "state_ident.h"), encoding="utf-8") as f:
        return f.read()


def struct_fields(src, name):
    """Returns [(field, type, array length or None)] of the typedef struct named name."""
    m = re.search(r"typedef struct \{([^{}]*)\}\s*" + re.escape(name) + r";", src)
    assert m, "no typedef struct %s in %s" % (name, WRITER)
    body = re.sub(r"/\*.*?\*/", "", m.group(1), flags=re.S)
    out = []
    for decl in body.split(";"):
        decl = decl.strip()
        if not decl:
            continue
        d = re.fullmatch(r"(\w+)\s+(\w+)((?:\[[^\]]+\])*)", decl)
        assert d, "unparsed field %r of %s" % (decl, name)
        out.append((d.group(2), d.group(1), d.group(3) or None))
    return out


def define(src, name):
    """Returns the integer value of a #define in the writer."""
    m = re.search(r"#define\s+" + name + r"\s+(\d+)u?\b", src)
    assert m, "no #define %s in %s" % (name, WRITER)
    return int(m.group(1))


class WriterLayout(unittest.TestCase):
    def test_header_fields(self):
        src = writer_source()
        sizes = {"OPENPETE_STATE_HASH_LEN": define(ident_source(), "OPENPETE_STATE_HASH_LEN"),
                 "OPENPETE_STATE_GAME_LEN": define(src, "OPENPETE_STATE_GAME_LEN")}
        want = []
        for field, ctype, arr in struct_fields(src, "openpete_state_header_t"):
            if ctype == "uint32_t" and arr is None:
                want.append((field, "I"))
            elif ctype == "char" and arr:
                want.append((field, "%ds" % sizes[arr.strip("[]")]))
            else:
                self.fail("header field %s %s%s has no format here" % (ctype, field, arr or ""))
        self.assertEqual(list(sf.HEADER_FIELDS), want)

    def test_version(self):
        self.assertEqual(max(sf.VERSIONS), define(writer_source(), "OPENPETE_STATE_VERSION"))

    def test_header_sizes(self):
        src = writer_source()
        size = re.search(r"sizeof\(openpete_state_header_t\) == (\d+)", src)
        self.assertEqual(sf.header_bytes(max(sf.VERSIONS)), int(size.group(1)))
        for v in sf.VERSIONS:
            if v == max(sf.VERSIONS):
                continue
            m = re.search(r"STATE_HEADER_V%d_BYTES == (\d+)" % v, src)
            self.assertTrue(m, "no STATE_HEADER_V%d_BYTES check in the writer" % v)
            self.assertEqual(sf.header_bytes(v), int(m.group(1)))

    def test_card_bytes(self):
        src = writer_source()
        path_len = define(src, "STATE_CARD_PATH_LEN")
        fields = struct_fields(src, "state_card_t")
        self.assertEqual(fields, [("flag", "uint8_t", "[2]"), ("held", "uint8_t", "[2]"),
                                  ("path", "char", "[2][STATE_CARD_PATH_LEN]")])
        self.assertEqual(sf.CARD_BYTES, 4 + 2 * path_len)


def synthetic(version=8, tag=b"v2:a@1#0123456789abcdef", registry=b"R" * 12, texreg=b"T" * 8):
    """Returns a state file image with small fixed sections and the given tail sections."""
    hn = sf.header_bytes(version)
    sizes = {"cpu_bytes": 4, "ram_bytes": 8, "scratch_bytes": 4, "vram_bytes": 8,
             "spu_state_bytes": 4, "spu_mem_bytes": 4, "cd_state_bytes": 8,
             "game_extra_bytes": 4, "arena_bytes": 4, "modset_tag_bytes": len(tag),
             "registry_bytes": len(registry), "texreg_bytes": len(texreg) if version >= 8 else 0}
    b = bytearray(hn)
    struct.pack_into("<II", b, 0, sf.MAGIC, version)
    for field, n in sizes.items():
        at, fmt = sf.FIELD_AT[field]
        if at < hn:
            struct.pack_into("<" + fmt, b, at, n)
    body = bytearray()
    for name, field in sf.SECTIONS[1:]:
        if name == "modset-tag":
            body += tag
        elif name == "registry":
            body += registry
        elif name == "texture-registry":
            body += texreg if version >= 8 else b""
        else:
            body += bytes([len(body) & 0xFF]) * (sf.CARD_BYTES if name == "card" else sizes[field])
    return b + body


class Walk(unittest.TestCase):
    def test_tail_sections(self):
        for v in sf.VERSIONS:
            b = synthetic(v)
            self.assertEqual(sf.section(b, "modset-tag"), b"v2:a@1#0123456789abcdef")
            self.assertEqual(sf.section(b, "registry"), b"R" * 12)
            self.assertEqual(sf.section(b, "texture-registry"), b"T" * 8 if v >= 8 else b"")

    def test_replace(self):
        b = synthetic()
        c = sf.replace_section(b, "modset-tag", b"a@1")
        self.assertEqual(sf.section(c, "modset-tag"), b"a@1")
        self.assertEqual(sf.section(c, "registry"), b"R" * 12)
        self.assertEqual(sf.section(c, "texture-registry"), b"T" * 8)
        self.assertEqual(len(c), len(b) - len(b"v2:a@1#0123456789abcdef") + 3)

    def test_unknown_version_names_writer(self):
        b = synthetic()
        struct.pack_into("<I", b, 4, max(sf.VERSIONS) + 1)
        with self.assertRaisesRegex(sf.StateFileError, "core/record/savestate.c"):
            sf.sections(b)

    def test_size_mismatch(self):
        with self.assertRaisesRegex(sf.StateFileError, "declares"):
            sf.sections(synthetic() + b"x")


if __name__ == "__main__":
    unittest.main()
