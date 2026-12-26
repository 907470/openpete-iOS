#!/usr/bin/env python3
"""Memory-card reader for tests/harness/check_modsave.sh (Spyro 1; Spyro 2 and 3 through game-records and field-offset).

The card holds one file, BASCUS-94228SPYRO, whose directory frame names
its first block; the file is a 0x200-byte header (title, clut, icon)
followed by three 0x600-byte SaveFile records. Per record: the body
0x000..0x58C is summed into m_Checksum at 0x58C, and the pad 0x590..0x600
is outside the checksum. A record is empty when m_LevelsVisited[0]
(record byte 0x40) is zero, the title's predicate.

Commands (each prints one line per fact and exits 0, or 1 on a failed
assertion, 2 on an unreadable card):
  records CARD                  index, empty, checksum, pad magic, pad hash
  same-outside-pads A B         byte-identical except the three pads
  same-records A B [--pads]     the three record bodies (and pads) identical;
                                the file header (icon) is not compared
  same A B                      byte-identical cards
  pad-magic CARD I MAGIC        record I's pad starts with MAGIC ("zero" for
                                an all-zero pad)
  flip CARD OUT I OFS           copy CARD to OUT with record I byte OFS
                                inverted (the checksum is left stale)
  edit CARD OUT I OFS           as flip, then the checksum fixed (an edit
                                made outside openpete)
  modsave FILE                  the sidecar's snapshots, one line each:
                                index, position, record hash, lineage, tag,
                                and per record id:schema:gap:size:fnv1a32
  snapshots FILE                the snapshot count (exit 1 when 0)
  make-modsave CARD OUT TAG     write a sidecar for CARD: one snapshot per
                                non-empty record, no mod records, tagged TAG
  game-records GAME CARD        Spyro 2 or 3: index, empty, checksum and
                                record hash per record (GAME spyro-2|spyro-3)
  field-offset GAME CARD I OFS  Spyro 2 or 3: the card-image offset of
                                record I byte OFS, in hex

Save-record file (core/mods/mod_save.c): "OPMODREC", u32 format, chunks (type[4],
u32 length, bytes), then the SHA-256 of everything before it. A GAME chunk is
a str game id and chunks; a SNAP chunk in it is a u32 save index and a
snapshot (hash[32], lineage[16], str tag, u32 n_rec, per record str id, u32
schema, u32 gap, u32 size, bytes). A str is u32 length + bytes. The file of
earlier versions, <card>.modsave: "OPMODSV1", u32 1, u32 index count, per
index u32 n then n snapshots, then the SHA-256.
"""
import hashlib
import sys

FILE_NAME = b"BASCUS-94228SPYRO"
BLOCK = 0x2000
REC0 = 0x200
REC = 0x600
CKS = 0x58C
PAD = 0x590


def file_offset(card):
    """Card offset of the save file's first block, from the directory frames."""
    for b in range(1, 16):
        d = card[0x80 * b:0x80 * b + 0x80]
        if d[0] == 0x51 and d[10:10 + len(FILE_NAME)] == FILE_NAME:
            return BLOCK * b
    return None


def load(path):
    with open(path, "rb") as f:
        card = f.read()
    off = file_offset(card)
    if off is None:
        print(f"{path}: no {FILE_NAME.decode()} file")
        sys.exit(2)
    return card, off


def record(card, off, i):
    a = off + REC0 + i * REC
    return card[a:a + REC]


def pad_spans(off):
    return [(off + REC0 + i * REC + PAD, off + REC0 + (i + 1) * REC) for i in range(3)]


def cmd_records(path):
    card, off = load(path)
    for i in range(3):
        r = record(card, off, i)
        cks_ok = sum(r[:CKS]) == int.from_bytes(r[CKS:CKS + 4], "little")
        pad = r[PAD:]
        magic = "zero" if not any(pad) else pad[:4].decode("latin-1")
        print(f"record {i} empty {int(r[0x40] == 0)} checksum {'ok' if cks_ok else 'bad'} "
              f"pad {magic} padhash {hashlib.sha256(pad).hexdigest()[:16]} "
              f"bodyhash {hashlib.sha256(r[:PAD]).hexdigest()[:16]}")
    return 0


def cmd_same_outside_pads(a, b):
    ca, oa = load(a)
    cb, ob = load(b)
    if len(ca) != len(cb) or oa != ob:
        print(f"layout differs: {len(ca)}@{oa:#x} vs {len(cb)}@{ob:#x}")
        return 1
    spans = pad_spans(oa)
    diff = [i for i in range(len(ca)) if ca[i] != cb[i]
            and not any(s <= i < e for s, e in spans)]
    print(f"bytes differing outside the pads: {len(diff)}"
          + (f" (first {diff[0]:#x})" if diff else ""))
    return 1 if diff else 0


def cmd_same_records(a, b, pads):
    ca, oa = load(a)
    cb, ob = load(b)
    end = REC if pads else PAD
    bad = [i for i in range(3) if record(ca, oa, i)[:end] != record(cb, ob, i)[:end]]
    print(f"records differing ({'with' if pads else 'without'} pads): {bad if bad else 'none'}")
    return 1 if bad else 0


def cmd_same(a, b):
    with open(a, "rb") as f:
        ca = f.read()
    with open(b, "rb") as f:
        cb = f.read()
    n = sum(1 for x, y in zip(ca, cb) if x != y) + abs(len(ca) - len(cb))
    print(f"bytes differing: {n}")
    return 1 if n else 0


def cmd_pad_magic(path, i, magic):
    card, off = load(path)
    pad = record(card, off, int(i))[PAD:]
    got = "zero" if not any(pad) else pad[:4].decode("latin-1")
    print(f"record {i} pad {got} (want {magic})")
    return 0 if got == magic else 1


def cmd_flip(path, out, i, ofs):
    card, off = load(path)
    a = off + REC0 + int(i) * REC + int(ofs, 0)
    b = bytearray(card)
    b[a] ^= 0xFF
    with open(out, "wb") as f:
        f.write(b)
    print(f"flipped card byte {a:#x} (record {i} +{int(ofs, 0):#x})")
    return 0


def cmd_edit(path, out, i, ofs):
    card, off = load(path)
    a = off + REC0 + int(i) * REC
    b = bytearray(card)
    b[a + int(ofs, 0)] ^= 0xFF
    b[a + CKS:a + CKS + 4] = (sum(b[a:a + CKS]) & 0xFFFFFFFF).to_bytes(4, "little")
    with open(out, "wb") as f:
        f.write(b)
    print(f"edited record {i} +{int(ofs, 0):#x}, checksum fixed")
    return 0


# Spyro 2 and 3: file name, first record, record size, checksum word,
# empty-predicate byte (games/spyro-{2,3}/mods/mod_save_desc.c).
GAMES = {
    "spyro-2": (b"BASCUS-94425SP2RR", 0x200, 0x600, 0x5A8, 0x11),
    "spyro-3": (b"BASCUS-94467SPY3_1", 0x280, 0x900, 0x8FC, 0x08),
}


def game_file(game, path):
    """The card bytes and the offset of GAME's save file, or exit 2."""
    name = GAMES[game][0]
    with open(path, "rb") as f:
        card = f.read()
    for b in range(1, 16):
        d = card[0x80 * b:0x80 * b + 0x80]
        if d[0] == 0x51 and d[10:10 + len(name)] == name:
            return card, BLOCK * b
    print(f"{path}: no {name.decode()} file")
    sys.exit(2)


def cmd_game_records(game, path):
    _, rec0, size, cks, empty = GAMES[game]
    card, off = game_file(game, path)
    for i in range(3):
        a = off + rec0 + i * size
        r = card[a:a + size]
        ok = sum(r[:cks]) & 0xFFFFFFFF == int.from_bytes(r[cks:cks + 4], "little")
        print(f"record {i} empty {int(r[empty] == 0)} checksum {'ok' if ok else 'bad'} "
              f"hash {hashlib.sha256(r).hexdigest()[:8]}")
    return 0


def cmd_field_offset(game, path, i, ofs):
    _, rec0, size, _, _ = GAMES[game]
    _, off = game_file(game, path)
    print(f"{off + rec0 + int(i) * size + int(ofs, 0):#x}")
    return 0


def fnv(b):
    h = 2166136261
    for x in b:
        h = ((h ^ x) * 16777619) & 0xFFFFFFFF
    return h


MAGIC, SHARED_MAGIC = b"OPMODREC", b"OPMODSV1"


def u32(v):
    return v.to_bytes(4, "little")


def chunk(kind, body):
    return kind + u32(len(body)) + body


def chunks(d, at=0):
    """Yield (type, body) for each chunk of d from at on."""
    while at < len(d):
        n = int.from_bytes(d[at + 4:at + 8], "little")
        if at + 8 + n > len(d):
            raise ValueError("a chunk runs past the end")
        yield d[at:at + 4], d[at + 8:at + 8 + n]
        at += 8 + n


def sections(path):
    """The games' sections of a save-record file: {game id: body behind the id}."""
    with open(path, "rb") as f:
        d = f.read()
    if d[:8] != MAGIC or hashlib.sha256(d[:-32]).digest() != d[-32:]:
        raise ValueError("bad magic or checksum")
    out = {}
    for kind, body in chunks(d[:-32], 12):
        if kind == b"GAME":
            n = int.from_bytes(body[:4], "little")
            out[body[4:4 + n].decode()] = body[4 + n:]
    return out


def write_sections(path, by_game):
    """Write a save-record file of the sections {game id: body behind the id}."""
    d = MAGIC + u32(1)
    for game, body in by_game.items():
        d += chunk(b"GAME", u32(len(game)) + game.encode() + body)
    with open(path, "wb") as f:
        f.write(d + hashlib.sha256(d).digest())


def snapshot(d):
    """(record hash, lineage, tag, records) of a snapshot's bytes."""
    at = [0]

    def num():
        return int.from_bytes(raw(4), "little")

    def raw(n):
        v = d[at[0]:at[0] + n]
        at[0] += n
        return v
    h, lin = raw(32), raw(16)
    tag = raw(num()).decode()
    recs = []
    for _ in range(num()):
        rid = raw(num()).decode()
        schema, gap, size = num(), num(), num()
        recs.append((rid, schema, gap, size, fnv(raw(size))))
    return h.hex()[:8], lin.hex()[:8], tag, recs


def parse_modsave(path, game=None):
    """The snapshots of one game's section, or of every section, as (index, place, hash, lineage, tag, records), by index."""
    out = []
    for name, body in sections(path).items():
        if game is not None and name != game:
            continue
        seen = {}
        for kind, b in chunks(body):
            if kind != b"SNAP":
                continue
            i = int.from_bytes(b[:4], "little")
            out.append((i, seen.setdefault(i, 0)) + snapshot(b[4:]))
            seen[i] += 1
    return sorted(out, key=lambda s: s[0])


def cmd_section(path, game):
    """Print the SHA-256 of a game's section."""
    body = sections(path).get(game)
    print(hashlib.sha256(body).hexdigest() if body is not None else "none")
    return 0 if body is not None else 1


def cmd_add_game(path, out, game, new):
    """Copy a save-record file with a second section, the snapshots of game under the id new."""
    s = sections(path)
    write_sections(out, {new: s[game], game: s[game]})
    print(f"wrote {out}")
    return 0


def cmd_to_shared(path, out, game):
    """Write a game's snapshots as the .modsave file earlier versions keep."""
    lists = [[] for _ in range(16)]
    for kind, b in chunks(sections(path)[game]):
        if kind == b"SNAP":
            lists[int.from_bytes(b[:4], "little")].append(b[4:])
    d = SHARED_MAGIC + u32(1) + u32(16) + b"".join(u32(len(x)) + b"".join(x) for x in lists)
    with open(out, "wb") as f:
        f.write(d + hashlib.sha256(d).digest())
    print(f"wrote {out}")
    return 0


def cmd_modsave(path, game=None):
    try:
        snaps = parse_modsave(path, game)
    except (OSError, ValueError) as e:
        print(f"{path}: {e}")
        return 2
    for i, k, h, lin, tag, recs in snaps:
        rs = " ".join(f"{r[0]}:{r[1]}:{r[2]}:{r[3]}:{r[4]:08x}" for r in recs)
        print(f"index {i} snap {k} hash {h} lineage {lin} tag \"{tag}\" recs {rs or '-'}")
    return 0


def cmd_snapshots(path):
    try:
        n = len(parse_modsave(path))
    except (OSError, ValueError) as e:
        print(f"{path}: {e}")
        return 1
    print(f"snapshots {n}")
    return 0 if n else 1


def cmd_make_modsave(path, out, tag):
    import os
    card, off = load(path)

    t = tag.encode()
    body = b""
    for i in range(3):
        r = record(card, off, i)
        if not r or r[0x40] == 0:
            continue
        body += chunk(b"SNAP", u32(i) + hashlib.sha256(r).digest() + os.urandom(16) + u32(len(t)) + t + u32(0))
    write_sections(out, {"spyro-1": body})
    print(f"wrote {out}")
    return 0


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 64
    cmd, args = argv[1], argv[2:]
    if cmd == "records" and len(args) == 1:
        return cmd_records(*args)
    if cmd == "same-outside-pads" and len(args) == 2:
        return cmd_same_outside_pads(*args)
    if cmd == "same-records" and len(args) in (2, 3):
        return cmd_same_records(args[0], args[1], len(args) == 3 and args[2] == "--pads")
    if cmd == "same" and len(args) == 2:
        return cmd_same(*args)
    if cmd == "pad-magic" and len(args) == 3:
        return cmd_pad_magic(*args)
    if cmd == "flip" and len(args) == 4:
        return cmd_flip(*args)
    if cmd == "edit" and len(args) == 4:
        return cmd_edit(*args)
    if cmd == "modsave" and len(args) in (1, 2):
        return cmd_modsave(*args)
    if cmd == "section" and len(args) == 2:
        return cmd_section(*args)
    if cmd == "add-game" and len(args) == 4:
        return cmd_add_game(*args)
    if cmd == "to-shared" and len(args) == 3:
        return cmd_to_shared(*args)
    if cmd == "make-modsave" and len(args) == 3:
        return cmd_make_modsave(*args)
    if cmd == "game-records" and len(args) == 2 and args[0] in GAMES:
        return cmd_game_records(*args)
    if cmd == "field-offset" and len(args) == 4 and args[0] in GAMES:
        return cmd_field_offset(*args)
    if cmd == "snapshots" and len(args) == 1:
        return cmd_snapshots(*args)
    print(__doc__)
    return 64


if __name__ == "__main__":
    sys.exit(main(sys.argv))
