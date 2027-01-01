#!/usr/bin/env python3
"""The lists of the engine's own texture filters, held against one another.

core/rhi/CMakeLists.txt compiles the engine's stages with sharp-bilinear, jinc2
and xbr when openpete is built. The stages with their defines and the values of
each filter stand there once more; the program has them in
core/mods/mod_filter_stages.c, mod_filter_builtin.c and
core/include/openpete_texture_filter.h. check_filter_mod.sh compares pictures,
which shows a wrong value only where a face of that stage is on the screen.
"""
import hashlib
import re
import struct
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def read(path):
    """Return a file of the repository as text."""
    return (ROOT / path).read_text()


def stages_of_cmake(text):
    """Return {stage: (source, {defines})} of RHI_FILTER_STAGES, and what every one is compiled with beside them."""
    block = re.search(r"set\(RHI_FILTER_STAGES(.*?)\"\)", text, re.S)[1] + '"'
    rows = [r.split() for r in re.findall(r'"([^"]+)"', block)]
    return {r[0]: (r[1], set(r[2:]) | {"OP_FORM_STOCK"}) for r in rows}


def stages_of_c(text):
    """Return the same of k_stages."""
    macros = {"FILT": set(re.findall(r'FORM\("([^"]+)"\)', re.search(r"^#define FILT (.*)$", text, re.M)[1]))}
    table = text[text.index("k_stages[] = {"):]
    table = table[:table.index("};")]
    out = {}
    for stock, source, defs in re.findall(r'\{ "([^"]+)\.frag\.spv",\s*"([^"]+)",\s*(.*?) \},', table):
        names = set(re.findall(r'FORM\("([^"]+)"\)', defs))
        out[stock] = (source, names | (macros["FILT"] if "FILT" in defs.split('"')[0] else set()))
    return out


def values_of_cmake(text):
    """Return {filter: {define: value}} of the rhi_filter_stages calls."""
    return {n: dict(d.split("=") for d in rest.split()) for n, rest in re.findall(r"^rhi_filter_stages\(([\w-]+) ([^)]*)\)", text, re.M)}


def values_of_c(text):
    """Return the same of k_rows, the OPENPETE_FILTER_* names as their numbers."""
    number = {"2X2": "0", "4X4": "1", "5X5": "2", "NOTHING": "0", "TEXELS": "1"}
    out = {}
    for row in re.findall(r"\.builtin = (.*?)\.key", text, re.S):
        name = re.match(r'"([^"]+)"', row)[1]
        get = lambda what: re.search(r"\.%s = (?:OPENPETE_FILTER_)?([\w.]+)" % what, row)
        v = {"OP_FILTER_FOOTPRINT": number[get("footprint")[1]], "OP_FILTER_SEES": number[get("sees")[1]], "OP_PICKS": get("picks")[1]}
        if get("hold"):
            f = struct.unpack("f", struct.pack("f", float(get("hold")[1].rstrip("f"))))[0]
            v["OP_FILTER_HOLD"] = "0.%09d" % int(f * 1e9 + .5)
        out[name] = v
    return out


class Lists(unittest.TestCase):
    """Each list against its other copy."""

    def setUp(self):
        self.cmake, self.builtin = read("core/rhi/CMakeLists.txt"), read("core/mods/mod_filter_builtin.c")

    def test_stages(self):
        """The build compiles the stages, and with the defines, that a mod's filter is compiled into."""
        want = stages_of_c(read("core/mods/mod_filter_stages.c"))
        self.assertGreaterEqual(len(want), 13)
        self.assertEqual(stages_of_cmake(self.cmake), want)

    def test_values(self):
        """Each filter has the values in the build that it has in the program."""
        want = values_of_c(self.builtin)
        self.assertEqual(len(want), 3)
        self.assertEqual(values_of_cmake(self.cmake), want)

    def test_common(self):
        """What every stage is compiled with beside the filter's values is what the program writes for a filter without these properties."""
        items = re.search(r"foreach\(d IN LISTS ARGN ITEMS ([^)]*)\)", self.cmake)[1].split()
        self.assertEqual(items, ["OP_FILTER_LIGHT=0", "OP_FILTER_TURNED=0", "OP_FORM_ALPHA_KEPT=0", "OP_FORM_LOOPS=0"])
        written = read("core/mods/mod_form.c")
        written = written[written.index("int mod_form_defines("):]
        names = set(re.findall(r"#define (OP_\w+)", written[:written.index("\n}\n")]))
        given = {d.split("=")[0] for d in items} | {k for v in values_of_cmake(self.cmake).values() for k in v} | {"OP_FORM_STOCK"}
        self.assertEqual(names - given, {"OP_FILTER_SPENT", "OP_FILTER_NUMBERS"})
        rows = self.builtin[self.builtin.index("k_rows"):]
        for field in ("light", "turned", "spent", "params"):
            self.assertNotRegex(rows, r"\.%s\b" % field)

    def test_choices(self):
        """Every choice behind nearest and bilinear is one of these filters, in this order, and has a text in the SDK."""
        offers = re.findall(r'\{ "([\w-]+)", "[^"]+" \}', read("core/include/openpete_texture_filter.h"))
        self.assertEqual(offers[:2], ["nearest", "bilinear"])
        self.assertEqual(offers[2:], list(values_of_c(self.builtin)))
        sdk = read("cmake/openpete_mod_sdk.cmake")
        for name, text in zip(offers[2:], re.findall(r'TEXT\("([^"]+)"\)', self.builtin), strict=True):
            self.assertEqual(text, f"openpete_filter_{name.replace('-', '_')}.glsl")
            self.assertIn(f"core/rhi/shaders/{text}\n", sdk)

    def test_words(self):
        """The vocabulary of the config file and of the knob has the same words."""
        offers = re.findall(r'\{ "([\w-]+)", "[^"]+" \}', read("core/include/openpete_texture_filter.h"))
        for path, name in (("core/config/config_schema.c", "v_texfilter"), ("core/config/knob_registry.c", "k_texfilter_names")):
            row = re.search(name + r"\[\] = \{([^}]*)\}", read(path))[1]
            self.assertEqual(re.findall(r'"([^"]+)"', row), offers, path)

    def test_modules(self):
        """The binary's generated source has every module, where a build directory is given."""
        if len(ARGS) < 1:
            self.skipTest("no build directory")
        text = (Path(ARGS[0]) / "core/rhi/rhi_shaders_embedded.c").read_text()
        rows = {n: (s, int(size), d) for n, s, size, d in re.findall(r'^    \{ "([^"]+)", (\w+), (\d+)u, 0x(\w+)ull \},$', text, re.M)}
        have = {n for n in rows if n.startswith("flt-")}
        want = {f"flt-{f}-{s}.frag.spv" for f in values_of_c(self.builtin) for s in stages_of_c(read("core/mods/mod_filter_stages.c"))}
        self.assertEqual(have, want)
        digests = [d for _, _, d in rows.values()]
        for name in sorted(have):
            self.assertEqual(digests.count(rows[name][2]), 1, f"{name} is another module's copy")
            at = text.index("unsigned char %s[] = {" % rows[name][0])
            blob = bytes(int(b, 16) for b in re.findall(r"0x(\w\w),", text[at:text.index("};", at)]))
            self.assertEqual(blob[:4], b"\x03\x02\x23\x07", name)
            self.assertEqual((len(blob), hashlib.sha256(blob).hexdigest()[:16]), rows[name][1:], name)


ARGS = []
if __name__ == "__main__":
    ARGS = sys.argv[1:]
    unittest.main(argv=sys.argv[:1], verbosity=1)
