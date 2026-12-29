#!/usr/bin/env python3
"""Tests for scripts/fences/state_meaning.py.

A copy of the sources the fence names is edited in a scratch directory: an
edit that moves or renames a saved field, changes the length of a saved array,
a stored address, a value the BIOS model keeps in guest RAM or a translated
call site, or edits the recompiler is refused at an unchanged
OPENPETE_STATE_ABI; a comment, a spacing change and code outside the rows are
not. A bump asks for a new ledger, an acceptance without a bump for a reason.
No build or game runs:
sandbox-guard: no-launch, rumble-guard: no-launch, input-lock-guard: no-launch,
xvfb-guard: no-launch
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", "..", ".."))
FENCE = os.path.join(ROOT, "scripts", "fences", "state_meaning.py")
sys.path.insert(0, os.path.dirname(FENCE))
import state_meaning as sm  # noqa: E402

RECOMPILER = "third_party/psxrecomp/recompiler"
# (file, text, its replacement): each changes what a saved byte means.
REFUSED = [
    (sm.SAVE, "int32_t cur_sector;\n    int32_t sector_size;", "int32_t sector_size;\n    int32_t cur_sector;"),
    (sm.SAVE, "uint8_t flag[2];\n    uint8_t held[2];", "uint8_t held[2];\n    uint8_t flag[2];"),
    (sm.SPU, "uint8_t  endx; ", "uint8_t  ended; "),
    (sm.ENV, "int16_t  level;     /* the current volume */", "uint16_t level;     /* the current volume */"),
    (sm.LIBSPU, "unsigned short	pitch;", "short	pitch;"),
    (sm.THUNKS, "PACK_ROW(1, 1, g_cd_read_cb)", "PACK_ROW(1, 1, g_vsync_cb)"),
    (sm.PACK_H, "PSYQ_THUNK_STATE_PACK_VER 12u", "PSYQ_THUNK_STATE_PACK_VER 13u"),
    (sm.ARENA, "#define GEN_BASE    0x81000000u", "#define GEN_BASE    0x82000000u"),
    ("core/include/openpete_vstream.h", "VSTREAM_HANDLE_BOUND 0x8000u", "VSTREAM_HANDLE_BOUND 0x4000u"),
    ("core/include/psxrt/psx_runtime.h", "uint32_t hi; ", "uint32_t lo_; "),
    (sm.S1_EXTRA, ".sony_image_base      = 0x8006FCF4u", ".sony_image_base      = 0x81006CF4u"),
    ("games/spyro-1/manifest/render_channels.toml", "addr = 0x8001F9AC", "addr = 0x8001F9B0"),
    (sm.SAVE, "#define STATE_CARD_PATH_LEN 1280", "#define STATE_CARD_PATH_LEN 1024"),
    (sm.BIOS, "#define MC_HANDLER_READ  0x5688u", "#define MC_HANDLER_READ  0x5689u"),
    (sm.BIOS, "#define K_BU_STAGE    0x9F28u", "#define K_BU_STAGE    0x9F30u"),
    (sm.MODSAVE, "uint32_t gen;\n    uint32_t epoch;", "uint32_t epoch;\n    uint32_t gen;"),
    (sm.MODSAVE, "KEY_UNKNOWN = 0, KEY_CLEARED, KEY_SET", "KEY_UNKNOWN = 0, KEY_SET, KEY_CLEARED"),
    ("core/include/openpete_mods.h", "    OPENPETE_ARENA_RANGES\n", "    OPENPETE_ARENA_RANGE_X,\n    OPENPETE_ARENA_RANGES\n"),
]
# Edits that change no saved byte's meaning.
CLEAN = [
    (sm.SAVE, "    int32_t cur_sector;\n", "    /* the head */\n    int32_t   cur_sector;\n"),
    (sm.SAVE, "#define IO_CHUNK (64u * 1024u)", "#define IO_CHUNK (32u * 1024u)"),
    (sm.BIOS, "#define BU_WAIT_MAX 600u", "#define BU_WAIT_MAX 601u"),
    ("core/include/psxrt/psx_runtime.h", "void     (*write_word)(uint32_t addr, uint32_t value);",
     "void     (*write_word)(uint32_t a, uint32_t value);"),
]


class Tree(unittest.TestCase):
    def setUp(self):
        self.root = tempfile.mkdtemp(prefix="state-meaning-")
        self.addCleanup(shutil.rmtree, self.root)
        files = {path for kind, path, _ in sm.ITEMS if kind != "recompiler"} | {sm.IDENT, sm.LEDGER}
        for rel in files:
            os.makedirs(os.path.dirname(os.path.join(self.root, rel)), exist_ok=True)
            shutil.copyfile(os.path.join(ROOT, rel), os.path.join(self.root, rel))
        shutil.copytree(os.path.join(ROOT, RECOMPILER), os.path.join(self.root, RECOMPILER),
                        ignore=shutil.ignore_patterns("build", "docs", "doc", ".git"))

    def fence(self, *args):
        """Run the fence on the scratch tree; return (exit code, its output)."""
        r = subprocess.run([sys.executable, FENCE, *args, self.root], text=True,
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        return r.returncode, r.stdout

    def edit(self, rel, old, new):
        """Replace the first occurrence of old in a scratch file; it must be there."""
        path = os.path.join(self.root, rel)
        with open(path, encoding="utf-8") as f:
            text = f.read()
        self.assertIn(old, text, "%s no longer holds the text this test edits" % rel)
        with open(path, "w", encoding="utf-8") as f:
            f.write(text.replace(old, new, 1))

    def test_checkout_is_recorded(self):
        self.assertEqual(self.fence("check")[0], 0, self.fence("check")[1])

    def test_changed_meaning_is_refused(self):
        for rel, old, new in REFUSED:
            with self.subTest(file=rel, new=new):
                self.edit(rel, old, new)
                rc, out = self.fence("check")
                self.assertEqual(rc, 67, out)
                self.assertIn(rel, out)
                self.edit(rel, new, old)
        self.assertEqual(self.fence("check")[0], 0)

    def test_array_lengths_are_rows(self):
        """Every macro that gives a recorded struct's array its length is a row too."""
        rows = {}
        for kind, path, name in sm.ITEMS:
            rows[(kind, path, name)] = sm.item_text(ROOT, kind, path, name) if kind != "recompiler" else ""
        named = {name for kind, _, name in rows if kind in ("define", "enum")}
        named |= {ln.split()[0] for (kind, _, _), text in rows.items() if kind == "defines" for ln in text.splitlines()}
        used = {m for (kind, _, _), text in rows.items() if kind == "struct"
                for m in re.findall(r"\[\s*([A-Z]\w+)", text)}
        self.assertIn("STATE_CARD_PATH_LEN", used)
        self.assertEqual(used - named, set())

    def test_other_edits_pass(self):
        for rel, old, new in CLEAN:
            self.edit(rel, old, new)
        rc, out = self.fence("check")
        self.assertEqual(rc, 0, out)

    def test_recompiler_edit_is_refused(self):
        self.edit(RECOMPILER + "/src/code_generator.cpp", "#include", "#include <cassert>\n#include")
        rc, out = self.fence("check")
        self.assertEqual(rc, 67, out)
        self.assertIn(RECOMPILER, out)

    def test_acceptance_needs_a_reason_or_a_bump(self):
        rel, old, new = REFUSED[0]
        self.edit(rel, old, new)
        self.assertEqual(self.fence("accept")[0], 67)
        self.assertEqual(self.fence("accept", "--reason", "the two are always equal")[0], 0)
        self.assertEqual(self.fence("check")[0], 0)
        with open(os.path.join(self.root, sm.LEDGER), encoding="utf-8") as f:
            self.assertEqual(f.read().count("the two are always equal"), 1)
        self.edit(sm.IDENT, "OPENPETE_STATE_ABI %d" % sm.current(self.root)[1], "OPENPETE_STATE_ABI 900")
        rc, out = self.fence("check")
        self.assertEqual(rc, 67, out)
        self.assertEqual(self.fence("accept")[0], 0)
        self.assertEqual(self.fence("check")[0], 0)
        with open(os.path.join(self.root, sm.LEDGER), encoding="utf-8") as f:
            self.assertNotIn("the two are always equal", f.read())

    def test_vanished_source_is_named(self):
        self.edit(sm.SAVE, "} state_cd_t;", "} state_drive_t;")
        rc, out = self.fence("check")
        self.assertEqual(rc, 64, out)
        self.assertIn("state_cd_t", out)


if __name__ == "__main__":
    unittest.main()
