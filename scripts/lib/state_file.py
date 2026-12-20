"""Section layout of an openpete state file, for harnesses that read or rewrite one.

The layout mirrors the writer, core/record/savestate.c: the header struct
openpete_state_header_t, the section order of openpete_state_image_capture,
and the walk of openpete_state_image_sections. A file of a version this
module does not know is refused with an error naming that writer, so a
version bump fails every reader here instead of reading at stale offsets;
scripts/lib/tests/test_state_file.py compares HEADER_FIELDS, VERSIONS and
CARD_BYTES against the writer's source.
"""
import struct

MAGIC = 0x3176534F  # 'OSv1' little-endian
WRITER = "core/record/savestate.c (openpete_state_header_t, openpete_state_image_sections)"

# openpete_state_header_t, in order: (name, struct format). The last
# field of each version's header is the one VERSIONS maps it to.
HEADER_FIELDS = (
    ("magic", "I"), ("version", "I"), ("ident", "32s"), ("frame", "I"),
    ("cpu_bytes", "I"), ("ram_bytes", "I"), ("scratch_bytes", "I"), ("vram_bytes", "I"),
    ("vbl", "I"), ("spu_state_bytes", "I"), ("spu_mem_bytes", "I"), ("cd_state_bytes", "I"),
    ("game_extra_bytes", "I"), ("modset_tag_bytes", "I"), ("arena_bytes", "I"),
    ("game", "12s"), ("vbl_device", "I"), ("park_ra", "I"), ("park_sp", "I"),
    ("consume", "I"), ("consume_write", "I"), ("registry_bytes", "I"), ("texreg_bytes", "I"),
)
# Versions this module reads -> the last header field the version carries.
VERSIONS = {7: "registry_bytes", 8: "texreg_bytes"}
# sizeof(state_card_t): two FLAG bytes, two held bytes, two 1280-byte paths.
CARD_BYTES = 4 + 2 * 1280

# Sections in file order: (name, header field holding its size). The card
# section has no header field; its size is CARD_BYTES.
SECTIONS = (
    ("header", None), ("cpu", "cpu_bytes"), ("ram", "ram_bytes"),
    ("scratch", "scratch_bytes"), ("vram", "vram_bytes"), ("spu", "spu_state_bytes"),
    ("spumem", "spu_mem_bytes"), ("cd", "cd_state_bytes"), ("card", None),
    ("game-extra", "game_extra_bytes"), ("arena", "arena_bytes"),
    ("modset-tag", "modset_tag_bytes"), ("registry", "registry_bytes"),
    ("texture-registry", "texreg_bytes"),
)


class StateFileError(Exception):
    """The bytes are not a state file of a version and layout this module reads."""


def _offsets():
    """Returns {field: (offset, format)} over HEADER_FIELDS, packed with no padding."""
    out, at = {}, 0
    for name, fmt in HEADER_FIELDS:
        out[name] = (at, fmt)
        at += struct.calcsize("<" + fmt)
    return out


FIELD_AT = _offsets()


def header_bytes(version):
    """Returns the header size of a version in VERSIONS."""
    at, fmt = FIELD_AT[VERSIONS[version]]
    return at + struct.calcsize("<" + fmt)


def read_header(b):
    """Returns the header fields as a dict; a field the version lacks reads 0.

    Raises StateFileError on a bad magic or a version outside VERSIONS.
    """
    if len(b) < 8:
        raise StateFileError("%d bytes: shorter than a state header" % len(b))
    magic, version = struct.unpack_from("<II", b, 0)
    if magic != MAGIC:
        raise StateFileError("magic 0x%08x is not 0x%08x" % (magic, MAGIC))
    if version not in VERSIONS:
        raise StateFileError("state file version %d; this reader knows versions %s. Update "
                             "scripts/lib/state_file.py from the writer, %s"
                             % (version, sorted(VERSIONS), WRITER))
    hn = header_bytes(version)
    if len(b) < hn:
        raise StateFileError("%d bytes: shorter than the v%d header (%d)" % (len(b), version, hn))
    h = {}
    for name, (at, fmt) in FIELD_AT.items():
        h[name] = struct.unpack_from("<" + fmt, b, at)[0] if at < hn else 0
    return h


def sections(b):
    """Returns {name: (offset, length)} in file order, as openpete_state_image_sections walks it.

    Raises StateFileError when the sections the header declares do not fill
    the file exactly.
    """
    h = read_header(b)
    out, off = {}, 0
    for name, field in SECTIONS:
        n = header_bytes(h["version"]) if name == "header" else \
            CARD_BYTES if name == "card" else h[field]
        out[name] = (off, n)
        off += n
    if off != len(b):
        raise StateFileError("the v%d header declares %d bytes, the file holds %d; the layout "
                             "differs from %s" % (h["version"], off, len(b), WRITER))
    return out


def section(b, name):
    """Returns the bytes of one section."""
    off, n = sections(b)[name]
    return bytes(b[off:off + n])


def replace_section(b, name, data):
    """Returns a copy of the file with one sized section replaced and its header size field set."""
    field = dict(SECTIONS)[name]
    if field is None:
        raise StateFileError("section %s has no header size field" % name)
    off, n = sections(b)[name]
    out = bytearray(b[:off]) + bytes(data) + bytearray(b[off + n:])
    at, fmt = FIELD_AT[field]
    struct.pack_into("<" + fmt, out, at, len(data))
    sections(out)
    return out
