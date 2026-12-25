#!/usr/bin/env python3
"""Tests of scene_filter_guard.py on modules assembled here."""
import os
import struct
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import scene_filter_guard as guard  # noqa: E402

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..")


def module(spec=(), io=()):
    """Return a SPIR-V module that declares these specialization ids and (storage, location) variables."""
    words, var = [0x07230203, 0x10000, 0, 99, 0], 10
    for s in spec:
        words += [4 << 16 | guard.OP_DECORATE, 50 + s, guard.DEC_SPEC_ID, s]
    for storage, loc in io:
        words += [4 << 16 | guard.OP_DECORATE, var, guard.DEC_LOCATION, loc,
                  4 << 16 | guard.OP_VARIABLE, 1, var, {"input": 1, "output": 3}[storage]]
        var += 1
    return struct.pack(f"<{len(words)}I", *words)


def tree():
    """Return a set of modules that passes."""
    return {"psx_scene.vert.spv": module(io=[("input", 7), ("output", 5)]),
            "psx_scene_filt.vert.spv": module(io=[("input", 7), ("input", 8), ("output", 11)]),
            "psx_scene.frag.spv": module(spec=[1, 2], io=[("input", 5)]),
            "psx_scene_filt.frag.spv": module(spec=[1, 2, 10], io=[("input", 5), ("input", 11)]),
            "shadow_decal_tex.vert.spv": module(io=[("input", 5), ("output", 2)]),
            "shadow_decal_tex_filt.vert.spv": module(io=[("input", 5), ("input", 8), ("output", 11)]),
            "shadow_decal_tex.frag.spv": module(spec=[0], io=[("input", 2)]),
            "shadow_decal_tex_filt.frag.spv": module(spec=[0, 10], io=[("input", 2), ("input", 11)])}


def census_tree():
    """Return a passing set of a harness build, whose fragment twins have both census forms."""
    m = tree()
    return m | {k.replace("_filt", c + "_filt"): v for k, v in m.items() if k.endswith("_filt.frag.spv")
                for c in guard.CENSUS}


class SceneFilterGuard(unittest.TestCase):
    """Each case changes one module of a passing set."""

    def refused(self, name, data, words):
        """Assert that the set with one module replaced is refused for the named reason."""
        m = tree()
        m[name] = data
        self.assertTrue(any(words in b for b in guard.check(m)[0]), guard.check(m)[0])

    def test_passes(self):
        """The unchanged set has no complaint."""
        self.assertEqual(guard.check(tree()), ([], 4, 4))

    def test_plain_with_constant(self):
        """A plain fragment stage with constant 10 is refused."""
        self.refused("psx_scene.frag.spv", module(spec=[1, 10]), "constant 10")

    def test_shadow_with_constant(self):
        """The shadow's plain fragment stage with constant 10 is refused."""
        self.refused("shadow_decal_tex.frag.spv", module(spec=[0, 10]), "constant 10")

    def test_family_missing(self):
        """A set without the shadow's twins is refused."""
        m = {k: v for k, v in tree().items() if not k.startswith("shadow_decal_tex_filt")}
        self.assertTrue(any("VACUOUS" in b for b in guard.check(m)[0]))

    def test_plain_with_input(self):
        """A plain vertex stage with the bound's input is refused."""
        self.refused("psx_scene.vert.spv", module(io=[("input", 8)]), "vertex input")

    def test_plain_with_varying(self):
        """A plain stage with the bound's varying is refused."""
        self.refused("psx_scene.frag.spv", module(io=[("input", 11)]), "varying")

    def test_twin_under_the_plain_name(self):
        """A twin's module in the plain stage's place is refused."""
        self.refused("psx_scene.frag.spv", tree()["psx_scene_filt.frag.spv"], "only a filtered twin")

    def test_twin_without_filter(self):
        """A twin that holds no filter is refused."""
        self.refused("psx_scene_filt.frag.spv", tree()["psx_scene.frag.spv"], "does not declare")

    def test_census_form(self):
        """A twin's census form is a twin of the same stage; without the filter's parts it is refused."""
        m = census_tree()
        self.assertEqual(guard.check(m), ([], 4, 8))
        m["psx_scene_census_filt.frag.spv"] = tree()["psx_scene.frag.spv"]
        self.assertTrue(any("does not declare" in b for b in guard.check(m)[0]))

    def test_twin_removed(self):
        """Each twin of a passing set, its census forms included, is missed when it is not there."""
        for full in (tree(), census_tree()):
            for name in [n for n in full if "_filt" in n]:
                bad = guard.check({k: v for k, v in full.items() if k != name})[0]
                self.assertTrue(any(f"no filtered twin {name}" in b for b in bad), (name, bad))

    def test_new_variant(self):
        """A plain variant built without a twin is refused, but for a stage that draws terrain alone."""
        plain = tree()["psx_scene.frag.spv"]
        self.assertTrue(any("no filtered twin psx_scene_new_filt" in b
                            for b in guard.check(tree() | {"psx_scene_new.frag.spv": plain})[0]))
        self.assertEqual(guard.check(tree() | {"psx_scene_key_rim.frag.spv": plain}), ([], 5, 4))

    def test_pipelines(self):
        """Every stage the renderer's filter_twin pipelines name is of a family the guard scans."""
        with open(os.path.join(ROOT, "core", "renderer", "native_render.c"), encoding="utf-8") as f:
            stages = guard.pipeline_stages(f.read())
        self.assertLessEqual({"psx_scene.vert.spv", "psx_scene.frag.spv", "psx_scene_key.frag.spv",
                              "shadow_decal_tex.vert.spv", "shadow_decal_tex.frag.spv"}, stages)
        self.assertEqual([s for s in stages if not s.startswith(guard.FAMILIES)], [])

    def test_pipeline_stages(self):
        """Only a description with filter_twin set gives its stages."""
        text = ('a = (rhi_pipeline_desc){ .vert_spv = "a.vert.spv", .frag_spv = "a.frag.spv", .filter_twin = true };'
                'b = (rhi_pipeline_desc){ .vert_spv = "b.vert.spv", .frag_spv = "b.frag.spv" };')
        self.assertEqual(guard.pipeline_stages(text), {"a.vert.spv", "a.frag.spv"})

    def test_vacuous(self):
        """A set without twins is refused."""
        m = {k: v for k, v in tree().items() if "_filt" not in k}
        self.assertTrue(any("VACUOUS" in b for b in guard.check(m)[0]))


if __name__ == "__main__":
    unittest.main()
