#!/usr/bin/env python3
"""Refuse filter code in the scene stages that draw at the nearest texel.

  scene_filter_guard.py STAMP SPV...

A scene stage (psx_scene*.spv) draws every textured model face, and the drop
shadow's stage (shadow_decal_tex*.spv) its sprite, while no texel filter is
on, so each holds no part of the filter: it declares no constant 10
(OP_SCENE_FILTER) and no variable at the texel bound's locations (8, the
vertex input the attached words feed, and 11, the varying). Its filtered twin
<stem>_filt (core/rhi/CMakeLists.txt rhi_scene_filt) declares the varying
always, the input in the vertex stage and the constant in a fragment stage.
A twin's census forms <stem>_census_filt and <stem>_censusctl_filt (harness
builds) are judged as twins of the same stage.

Every twin is also judged by the plain stage's rule and must break it, so a
scan that finds nothing in a module that holds the filter fails here.

Every plain stage scanned owes a twin: a pipeline whose twin is missing draws
at the nearest texel under every filter and only logs it. The _rim stages owe
none, for they draw terrain alone (TERRAIN_ONLY). Where one census form of a
twin is built, every fragment twin owes both. The selftest compares the
families with the stages the renderer's filter_twin pipelines name
(pipeline_stages). The
scan refuses to pass without the vertex twin and a fragment twin of each
family (FAMILIES).
Writes STAMP on success.
"""
import os
import re
import struct
import sys

FILTER_CONSTANT = 10
BOUND_INPUT, BOUND_VARYING = 8, 11
OP_VARIABLE, OP_DECORATE = 59, 71
DEC_SPEC_ID, DEC_LOCATION = 1, 30
STORAGE = {1: "input", 3: "output"}
FAMILIES = ("psx_scene", "shadow_decal_tex")
TERRAIN_ONLY = "_rim"
CENSUS = ("_census", "_censusctl")


def declarations(data):
    """Return the specialization ids and the (storage, location) pairs a SPIR-V module's bytes declare."""
    words = struct.unpack(f"<{len(data) // 4}I", data[:len(data) // 4 * 4])
    if len(words) < 5 or words[0] != 0x07230203:
        raise ValueError("not a SPIR-V module")
    spec, where, storage, i = set(), {}, {}, 5
    while i < len(words):
        count, op = words[i] >> 16, words[i] & 0xFFFF
        if count == 0 or i + count > len(words):
            raise ValueError(f"bad instruction length at word {i}")
        if op == OP_DECORATE and count >= 4 and words[i + 2] == DEC_SPEC_ID:
            spec.add(words[i + 3])
        elif op == OP_DECORATE and count >= 4 and words[i + 2] == DEC_LOCATION:
            where[words[i + 1]] = words[i + 3]
        elif op == OP_VARIABLE and count >= 4:
            storage[words[i + 2]] = words[i + 3]
        i += count
    return spec, {(STORAGE[storage[v]], loc) for v, loc in where.items() if storage.get(v) in STORAGE}


def filter_parts(data, vertex):
    """Return the names of the filter's parts a stage's bytes declare."""
    spec, io = declarations(data)
    want = {"constant 10": FILTER_CONSTANT in spec,
            "the bound's varying": (("output" if vertex else "input"), BOUND_VARYING) in io,
            "the bound's vertex input": vertex and ("input", BOUND_INPUT) in io}
    return [name for name, found in want.items() if found]


def pipeline_stages(source):
    """Return the .spv names of the pipelines a C source describes with filter_twin set."""
    return {name for block in source.split("};") if re.search(r"\.filter_twin\s*=\s*true", block)
            for name in re.findall(r'\.(?:vert|frag)_spv\s*=\s*"([^"]+)"', block[block.rfind("rhi_pipeline_desc"):])}


def missing_twins(modules):
    """Return a complaint per twin a plain stage of {file name: bytes} owes and lacks."""
    census = any(f"{c}_filt." in name for name in modules for c in CENSUS)
    bad = []
    for name in sorted(modules):
        stem, rest = name.split(".", 1)
        if stem.endswith(("_filt", TERRAIN_ONLY)):
            continue
        forms = ("",) + (CENSUS if census and rest.startswith("frag") else ())
        bad += [f"{name} has no filtered twin {stem}{c}_filt.{rest}" for c in forms
                if f"{stem}{c}_filt.{rest}" not in modules]
    return bad


def check(modules):
    """Judge {file name: bytes}; return the complaints and the counts of plain stages and twins."""
    bad, plain, twins = [], 0, set()
    for name, data in sorted(modules.items()):
        stem, vertex = name.split(".")[0], ".vert." in name
        parts = filter_parts(data, vertex)
        if not stem.endswith("_filt"):
            plain += 1
            bad += [f"{name} declares {p}, which only a filtered twin may" for p in parts]
            continue
        twins.add((stem, vertex))
        if re.sub(r"(_census(ctl)?)?_filt\.", ".", name) not in modules:
            bad.append(f"{name} has no plain stage")
        need = {"the bound's varying", "the bound's vertex input"} if vertex else {"the bound's varying", "constant 10"}
        bad += [f"{name} does not declare {p}" for p in sorted(need - set(parts))]
    if not plain or any((f + "_filt", True) not in twins or not any(s.startswith(f) and not v for s, v in twins)
                        for f in FAMILIES):
        bad.append("VACUOUS: the scene stages and their twins were not all scanned")
    return bad + missing_twins(modules), plain, len(twins)


def main(argv):
    """Scan the scene modules among argv[2:]; return the exit code."""
    if len(argv) < 3:
        print(__doc__, file=sys.stderr)
        return 2
    names = [p for p in argv[2:] if os.path.basename(p).startswith(FAMILIES)]
    bad, plain, twins = check({os.path.basename(p): open(p, "rb").read() for p in names})
    print(f"scene-filter: {plain} plain scene stages hold no filter part, {twins} filtered twins hold theirs"
          if not bad else f"scene-filter: {plain} plain scene stages, {twins} filtered twins scanned")
    for b in bad:
        print(f"scene-filter: {b}", file=sys.stderr)
    if bad:
        return 1
    with open(argv[1], "w") as f:
        f.write("ok\n")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
