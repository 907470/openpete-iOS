#!/usr/bin/env python3
"""Fence: a savestate's layout and meaning change only with OPENPETE_STATE_ABI.

A state file loads in every build with the same OPENPETE_STATE_ABI, register
file (OPENPETE_RECOMP_ABI_VERSION) and game code (core/record/state_ident.h).
Nothing else in the file's identity turns with a build, so a change to what a
saved byte means has to change that number, and this fence holds the sources
that decide it. Each row of baselines/state/meaning.tsv is one of them with
the digest of its text (comments and spacing aside):
  - the structs, tables and writers of the sections: header, registers, SPU,
    drive, card, latch pack, mod arena, mod registry, texture registry, the
    mods' save block and its pending writes;
  - the lengths of their arrays, each a row of its own;
  - the unit and the codes of latch-pack words: the drive head's time, how a
    deferred read ends;
  - the constants stored addresses and handles are built from: the arena's
    bases, the vertex-stream handle bound, the scratch pool's base and window;
  - what the BIOS model keeps in guest kernel RAM: the addresses of its work
    areas, the offsets in its control blocks, the handler values and codes;
  - what the translated code can change about guest state: the recompiler's
    source and the call sites it is told to replace.
Entry lists, the host compiler and its flags are left out: they decide which
code exists and how fast it runs, not what it leaves in guest memory.

A changed row is refused until one of these is true:
  the meaning changed   bump OPENPETE_STATE_ABI, then run `accept`; states
                        written before are refused at load
  it did not            `accept --reason "<why a state written before still
                        reads right>"`; the reason stands in the row

Run:
  python3 scripts/fences/state_meaning.py check [root]     (build target)
  python3 scripts/fences/state_meaning.py accept [--reason TEXT] [root]
Exit: 0 clean, 67 a changed, missing or unlisted row, 64 a source this file
names is gone (follow the move in ITEMS).

rumble-guard: no-launch, wslenv-guard: no-launch, input-lock-guard: no-launch
"""
import hashlib
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import recomp_stamp  # noqa: E402

LEDGER = "baselines/state/meaning.tsv"
IDENT = "core/record/state_ident.h"
SAVE = "core/record/savestate.c"
SPU = "third_party/PsyCross/src/audio/PsyX_SPUAL.cpp"
ENV = "third_party/PsyCross/src/audio/PsyX_SPUEnvelope.h"
LIBSPU = "third_party/PsyCross/include/psx/libspu.h"
MMIO = "core/include/openpete_cdrom_mmio.h"
ARENA = "core/mods/mod_arena.c"
REGISTRY = "core/mods/mod_registry.c"
TEXPACK = "core/host/texture_pack.c"
THUNKS = "games/common/psyq/psyq_thunks.cpp"
PACK_H = "games/common/psyq/psyq_thunk_state.h"
S1_EXTRA = "games/spyro-1/game_extras_impl.c"
BIOS = "core/psx/psx_bios.c"
MODSAVE = "core/mods/mod_save.c"

# (kind, file, name). struct: a typedef struct; body: a function; table: an
# initialised array; define: a macro's value; defines: every macro whose whole
# name a pattern matches, in any order; enum: the enum that has a member; line: the one line a pattern
# matches; sites: the inline site tables of a render-channel manifest;
# recompiler: the recompiler's source tree.
ITEMS = [
    ("struct", SAVE, "openpete_state_header_t"),
    ("struct", SAVE, "state_cd_t"),
    ("struct", SAVE, "state_card_t"),
    ("define", SAVE, "OPENPETE_STATE_GAME_LEN"),
    ("define", IDENT, "OPENPETE_STATE_HASH_LEN"),
    ("define", SAVE, "STATE_CARD_PATH_LEN"),
    ("struct", MMIO, "openpete_cdrom_mmio_pending_t"),
    ("struct", MMIO, "openpete_cdrom_mmio_state_t"),
    ("define", MMIO, "OPENPETE_CDROM_MMIO_FIFO"),
    ("define", MMIO, "OPENPETE_CDROM_MMIO_QUEUE"),
    ("defines", BIOS, r"(?:K|FCB|DCB|EVCB|EV_STATUS|MC_HANDLER|MC_NODE|SIO0_NODE|MC_STATUS|MC_FLAG|BU_OP|BU_DIR)_\w+"),
    ("define", BIOS, "EV_HANDLE_BASE"),
    ("define", "core/include/openpete_memcard.h", "OPENPETE_PSX_BIOS_CARD_DIR"),
    ("define", "core/include/openpete_memcard.h", "OPENPETE_PSX_BIOS_CARD_DIR_PORT"),
    ("struct", "core/include/psxrt/psx_runtime.h", "CPUState"),
    ("struct", LIBSPU, "SpuVolume"),
    ("struct", LIBSPU, "SpuVoiceAttr"),
    ("struct", ENV, "PsyX_SPUEnvelope"),
    ("struct", ENV, "PsyX_SPUSweep"),
    ("struct", SPU, "SPUALVoice"),
    ("struct", SPU, "SPUALCommon"),
    ("struct", SPU, "SPUALState"),
    ("struct", ARENA, "arena_state_hdr_t"),
    ("struct", ARENA, "arena_rec_t"),
    ("enum", "core/include/openpete_mods.h", "OPENPETE_ARENA_RANGES"),
    ("define", "core/include/openpete_mods.h", "OPENPETE_ARENA_OWNER_MAX"),
    ("struct", MODSAVE, "ms_block_t"),
    ("struct", MODSAVE, "ms_row_t"),
    ("enum", MODSAVE, "KEY_UNKNOWN"),
    ("enum", MODSAVE, "HELD_NONE"),
    ("body", MODSAVE, "openpete_modsave_block_save"),
    ("body", MODSAVE, "issue_record"),
    ("body", MODSAVE, "put_snap"),
    ("defines", MODSAVE, r"MS_(?:ID_LEN|BLOCK_MAGIC|BLOCK_VER|PEND_MAGIC)"),
    ("define", "core/include/openpete_modsave.h", "OPENPETE_MODSAVE_LEGACY_MAX"),
    ("struct", REGISTRY, "registry_state_hdr_t"),
    ("struct", REGISTRY, "registry_state_row_t"),
    ("body", TEXPACK, "tp_state_put"),
    ("define", PACK_H, "PSYQ_THUNK_STATE_PACK_VER"),
    ("define", PACK_H, "PSYQ_THUNK_STATE_WORDS"),
    ("table", THUNKS, "k_pack_rows"),
    ("body", THUNKS, "pad_state_save"),
    ("body", THUNKS, "psyq_thunk_state_save"),
    ("define", THUNKS, "CD_HEAD_TU"),
    ("line", THUNKS, r"CD_DEFER_NONE = "),
    ("body", S1_EXTRA, "spyro1_state_extra_save"),
    ("define", ARENA, "DMA_BASE"),
    ("define", ARENA, "UPPER_OFF"),
    ("define", ARENA, "GEN_BASE"),
    ("define", "core/include/openpete_vstream.h", "VSTREAM_HANDLE_BOUND"),
    ("line", S1_EXTRA, r"\.sony_image_base\s*="),
    ("line", "games/spyro-1/recomp.conf", r"^SONY_IMAGE_WINDOW="),
    ("line", "games/spyro-2/recomp.conf", r"^SONY_IMAGE_WINDOW="),
    ("line", "games/spyro-3/recomp.conf", r"^SONY_IMAGE_WINDOW="),
    ("sites", "games/spyro-1/manifest/render_channels.toml", "substitution_sites"),
    ("recompiler", recomp_stamp.SRC_REL.replace(os.sep, "/"), "source"),
]


class Gone(Exception):
    """A source or name in ITEMS that the tree does not have."""


def strip_comments(text):
    """Remove C comments, leaving string and character literals whole."""
    pat = re.compile(r"/\*.*?\*/|//[^\n]*|(\"(?:\\.|[^\"\\\n])*\"|'(?:\\.|[^'\\\n])*')", re.S)
    return pat.sub(lambda m: m.group(1) or " ", text)


def close_brace(code, i):
    """Return the index just past the brace closing the one at i."""
    depth = 0
    for j in range(i, len(code)):
        depth += {"{": 1, "}": -1}.get(code[j], 0)
        if depth == 0:
            return j + 1
    raise Gone("unbalanced braces")


def only(found, name):
    """Return the one element of found, or raise naming what was looked for."""
    if len(found) != 1:
        raise Gone("%d places define %s" % (len(found), name))
    return found[0]


def struct_text(code, name):
    """Return the typedef struct's body; a CPUState ends where its callbacks begin."""
    found = []
    for m in re.finditer(r"\btypedef\s+struct\s*\w*\s*\{", code):
        end = close_brace(code, m.end() - 1)
        if re.match(r"\s*%s\s*;" % re.escape(name), code[end:]):
            found.append(code[m.end() - 1:end])
    body = only(found, name)
    return body.split("(*read_word)")[0] if name == "CPUState" else body


def body_text(code, name):
    """Return the function's definition from its name to its closing brace."""
    found = []
    for m in re.finditer(r"\b%s\s*\([^;{}]*\)\s*(?:OP_\w+\([^)]*\)\s*)?\{" % re.escape(name), code):
        found.append(code[m.start():close_brace(code, m.end() - 1)])
    return only(found, name)


def table_text(code, name):
    """Return the initialiser of the array."""
    found = [code[m.end() - 1:close_brace(code, m.end() - 1)]
             for m in re.finditer(r"\b%s\s*\[[^\]]*\]\s*=\s*\{" % re.escape(name), code)]
    return only(found, name)


def enum_text(code, name):
    """Return the members of the enum that has one of this name."""
    found = [m.group(1) for m in re.finditer(r"\benum\s*\w*\s*\{([^}]*)\}", code)
             if re.search(r"\b%s\b" % re.escape(name), m.group(1))]
    return only(found, name)


def item_text(root, kind, path, name):
    """Return the text an item's digest covers."""
    if kind == "recompiler":
        ident = recomp_stamp.recomp_id(root)
        if ident is None:
            raise Gone("no recompiler source")
        return ident
    try:
        with open(os.path.join(root, path), encoding="utf-8") as f:
            text = f.read()
    except OSError as e:
        raise Gone(e.strerror) from e
    if kind == "sites":
        # The order of the rows and the prose around them change no site.
        rows = [" ".join(r.split()) for r in re.findall(r"^\s*(\{\s*addr\s*=[^}]*\})", text, re.M)]
        if not rows:
            raise Gone("no site row")
        return "\n".join(sorted(rows))
    if kind == "line":
        hits = [ln.split("#")[0] if path.endswith(".conf") else ln
                for ln in text.splitlines() if re.search(name, ln)]
        return only(hits, name)
    code = strip_comments(text)
    if kind == "define":
        return only(re.findall(r"^[ \t]*#[ \t]*define[ \t]+%s[ \t]+([^\n]*)" % re.escape(name), code, re.M), name)
    if kind == "defines":
        found = re.findall(r"^[ \t]*#[ \t]*define[ \t]+(%s)[ \t]+([^\n]*)" % name, code, re.M)
        if not found:
            raise Gone("no such macro")
        return "\n".join(sorted(" ".join(" ".join(f).split()) for f in found))
    return {"struct": struct_text, "body": body_text, "table": table_text, "enum": enum_text}[kind](code, name)


def digest(text):
    """Return the 16-digit digest of a text with its spacing collapsed."""
    return hashlib.sha256(" ".join(text.split()).encode()).hexdigest()[:16]


def row_id(kind, path, name):
    """Return the ledger key of an item."""
    if kind == "defines":
        return path + ":defines"
    return "%s:%s" % (path, re.sub(r"[\\^$*+]|\bs\b", "", name).strip(". =") if kind == "line" else name)


def current(root):
    """Return ({row id: digest}, ABI) of the tree."""
    rows = {}
    for kind, path, name in ITEMS:
        try:
            rows[row_id(kind, path, name)] = digest(item_text(root, kind, path, name))
        except Gone as e:
            raise Gone("%s (%s): %s" % (path, name, e)) from e
    return rows, int(item_text(root, "define", IDENT, "OPENPETE_STATE_ABI").strip().rstrip("u"))


def read_ledger(root):
    """Return ({row id: (digest, reason)}, ABI) of the ledger, empty when it is absent."""
    rows, abi = {}, 0
    try:
        with open(os.path.join(root, LEDGER), encoding="utf-8") as f:
            for line in f.read().splitlines():
                m = re.match(r"# abi: (\d+)$", line)
                if m:
                    abi = int(m.group(1))
                elif line and not line.startswith("#"):
                    key, dig, why = (line.split("\t") + ["", ""])[:3]
                    rows[key] = (dig, why)
    except FileNotFoundError:
        pass
    return rows, abi


def write_ledger(root, rows, abi):
    """Write the ledger."""
    path = os.path.join(root, LEDGER)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path + ".tmp", "w", encoding="utf-8") as f:
        f.write("# What decides the layout and meaning of a savestate, by digest, at one\n"
                "# OPENPETE_STATE_ABI. Written by scripts/fences/state_meaning.py accept.\n"
                "# source\tdigest\twhy states of this number still read right\n"
                "# abi: %d\n" % abi)
        for key in sorted(rows):
            f.write("\t".join((key,) + rows[key]).rstrip("\t") + "\n")
    os.replace(path + ".tmp", path)


def main(argv):
    """Run check or accept; return the exit code."""
    args = argv[2:]
    reason = ""
    if "--reason" in args:
        i = args.index("--reason")
        reason = " ".join(args[i + 1].split()) if i + 1 < len(args) else ""
        del args[i:i + 2]
    if len(argv) < 2 or argv[1] not in ("check", "accept") or len(args) > 1:
        print(__doc__, file=sys.stderr)
        return 64
    root = args[0] if args else os.getcwd()
    try:
        now, abi = current(root)
    except Gone as e:
        print("state-meaning: %s; follow the move in ITEMS (scripts/fences/state_meaning.py)" % e, file=sys.stderr)
        return 64
    held, held_abi = read_ledger(root)
    changed = [k for k in sorted(set(now) | set(held)) if now.get(k) != held.get(k, ("",))[0]]
    if argv[1] == "check":
        if not changed and abi == held_abi:
            print("state-meaning: %d sources as recorded at state ABI %d" % (len(now), abi))
            return 0
        if abi != held_abi:
            print("state-meaning: OPENPETE_STATE_ABI is %d, the ledger's %d: run `python3 "
                  "scripts/fences/state_meaning.py accept`" % (abi, held_abi), file=sys.stderr)
        for k in changed:
            print("state-meaning: %s %s" % (k, "changed" if k in now and k in held else
                                            "is not in the ledger" if k in now else "left the list"), file=sys.stderr)
        if changed and abi == held_abi:
            print("  Does a state written before the change still read right?\n"
                  "  no:  bump OPENPETE_STATE_ABI (%s), then `state_meaning.py accept`\n"
                  "  yes: `state_meaning.py accept --reason \"<why>\"`" % IDENT, file=sys.stderr)
        return 67
    if held_abi == abi and changed and not reason:
        print("state-meaning: accept at an unchanged OPENPETE_STATE_ABI needs --reason", file=sys.stderr)
        return 67
    if abi < held_abi:
        print("state-meaning: OPENPETE_STATE_ABI went back from %d to %d" % (held_abi, abi), file=sys.stderr)
        return 67
    keep = held if abi == held_abi else {}
    rows = {k: (now[k], reason if k in changed and keep else keep.get(k, ("", ""))[1]) for k in now}
    write_ledger(root, rows, abi)
    print("state-meaning: %d sources recorded at state ABI %d, %d changed" % (len(rows), abi, len(changed)))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
