"""A made-up openpete run for the tests of the oracle gate and its callers.

`healthy(row)` is the expectation and the log of a run with nothing wrong, for
each kind of row the gate has; SPOILS are the faults a run can have, each one
change to that log. A log line has the wording openpete prints."""
import re

RECORDS = 40

# What each kind of row owes beyond the stock row, and the lines that show it.
ROWS = {
    "stock": ({}, ""),
    "clock": ({"clock": True},
              "psxtrace: clock: vblpos delivered=11 covered=2 late=0 skipped=0 pending=0 of 13; spuq charged=22 unmatched=0 unmade=0 of 22;"
              " key-on rows before the SPU clock's seed=0 (seed tick 1); spureg charged=33 of 33;\n"),
    "windows": ({"clock": True, "load_windows": True},
                "psxtrace: load windows: 3 closed; regions differed up to 22 of 32 VBLs past a read's end (record 7)\n"
                "psxtrace: clock: vblpos delivered=11 covered=2; spuq charged=22 unmatched=0; spureg charged=33 of 33;\n"),
    "windowed": ({"windowed": True, "ram_guard": True},
                 "present-ram: write refusal armed: the present thread resolves guest RAM read-only\n"
                 "present-thread: started: eager scenes present on their own targets\n"
                 "present-thread: 37 scene(s) presented, 1 refused by the swapchain, 1 render(s) refused, 1 staged frame(s) discarded;"
                 " 2 presented late (3.8 ms mean, 59.9 ms max), 1 dropped to drain the queue; 18 intermediate scene(s) presented\n"
                 "scene-ring: 43 scene(s) published, 40 presented, 2 superseded unpresented, 0 refused (ring full)\n"
                 "sub-tick: 18 re-extract(s) presented: 18 eager, 0 inline\n"
                 "subtick-view: RAM guard: armed_presents=37 armed_windows=37 hits=0\n"),
    "re-extract": ({"reextract": True, "ram_guard": True},
                   "headless-rex: re-extracts=9 view_opens=9 view_restores=9 spans=12\n"
                   "subtick-view: RAM guard: armed_presents=9 armed_windows=9 hits=0\n"),
    "runahead": ({"runahead": 2}, "runahead: armed: leading presentation by 2\nsavestate: in-memory state load refused\n"),
    "extras": ({"terrain_cache": True, "sector_filled": True, "scan_watch": True, "ident_audit": True},
               "tercache: bakes=5 grow=0\nsector-filled: windows=4 engaged=2\n[s3-scan] watch: armed=1 hits=0\n[ident-audit 7] same\n"),
}

BASE = """boot: PSX EXE: pc=0x8005478C gp=0
psxtrace: ratchet: strict, every differing row fails
boot: game fiber: dispatching 0x8005478C
{extra}psxtrace: summary: records={n} frames_compared={n} not_compared=0 skipped=0 hash_mismatches=0 first_div_frame=0 first_non_neutral_div=none frame=0
psxtrace: zero-change regions justified (constant_ok): crt0_heap
psxtrace: zero-change regions unjustified: none
psxtrace: schedule: consumed 9/9 waited VSync rows, 3/3 reads (3 sync, 0 async), 1/1 seeds
psxtrace: gte: records={i} mismatches=0 ops_hashed=900 ref_ops=900 skipped=0 mism_ops=0 mism_hash=0 mism_written=0 first_mismatch=-
psxtrace: ratchet: key=strict armed=1 gte rows=0 vbl rows=0 bursts=0; new=0 stale=0
psxtrace: verifier end: clean (hard_failed=0, CD-load transients absorbed=0, gameplay bursts=0, heal_window=600 ticks, neutral bursts=0)
native-feed: captures=40 fed=40 tris=1 headless=1
openpete-exit: reason={reason} frames=9 key=9 key_kind=vbl ms=1 code=0
music: summary: stream_starts=3 mode_rt_cleared=2 reads_rt_clear=0 cd_input_frames=1
"""


def healthy(row="stock", records=RECORDS, reached=None):
    """Return (expectation, log) of a run of ROW with nothing wrong; REACHED makes it a short run asked for."""
    owes, extra = ROWS[row]
    want = {"schema": 2, "game": "spyro-2", "golden": "golden.bin", "reference": "ares", "reference_id": "0" * 40, "records": records,
            "truncate": 0 if reached is None else 100, "exit_code": 0, "gte": True, "tolerated": "strict", "clock": False, "load_windows": False, "schedule": True, "windowed": False, "ram_guard": False,
            "reextract": False, "native_feed": True, "terrain_cache": False, "sector_filled": False, "runahead": 0, "scan_watch": False,
            "ident_audit": False, "card_left": "-", "card_reference": "-", "music_rt_cleared_min": 1, "music_rt_clear_max": 0,
            "constant_regions": {}, "constant_reason": "-", "allowed": []}
    want.update(owes)
    n = records if reached is None else reached
    return want, BASE.format(extra=extra, n=n, i=n - 1, reason="psxtrace-eof" if reached is None else "frame-limit")


def sub(pattern, replacement):
    """Return a fault that rewrites the log's one match of PATTERN, or fails when there is none."""
    def spoil(log):
        """Apply the rewrite."""
        out, n = re.subn(pattern, replacement, log, count=1, flags=re.M)
        if n != 1:
            raise ValueError(f"the log has no {pattern!r}")
        return out
    return spoil


def drop(pattern):
    """Return a fault that removes the line PATTERN is on."""
    return sub(r"^.*(?:" + pattern + r").*\n", "")


# A run that differs in one record of each class, as the verifier logs it.
DIFFERS = {
    "gte": "7 9/00000000000000aa/00000000000000ff 7/00000000000000bb/00000000000000ff",
    "vbl": "11 3 1",
    "bursts": "g_Spu 20 21 00000000000000cc",
    "regions": {"g_Spu": "2 20 21 00000000000000dd", "spu_voice_table": "5 3 19 00000000000000ee"},
}


def differing(log):
    """Return LOG with the rows of DIFFERS, as a run held to a list `golden` has them."""
    rows = "".join(f"psxtrace: {word} row: {DIFFERS[cls]}\n" for cls, word in (("gte", "gte"), ("vbl", "vbl"), ("bursts", "burst")))
    rows += "".join(f"psxtrace: region row: {region} {row}\n" for region, row in DIFFERS["regions"].items())
    log = log.replace("mismatches=0 ops_hashed", "mismatches=1 ops_hashed")
    return log.replace("psxtrace: ratchet: key=strict armed=1 gte rows=0 vbl rows=0 bursts=0",
                       rows + "psxtrace: ratchet: key=golden armed=1 gte rows=1 vbl rows=1 bursts=1")


# name -> (row, the check that must object, the fault)
SPOILS = {
    "no-entry": ("stock", "entry", drop("game fiber")),
    "other-entry": ("stock", "entry", sub("dispatching 0x8005478C", "dispatching 0x80054784")),
    "no-exit-line": ("stock", "exit", drop("openpete-exit")),
    "stopped-early": ("stock", "exit", sub("reason=psxtrace-eof", "reason=frame-limit")),
    "short-count": ("stock", "records", sub("records=40 frames_compared=40", "records=21 frames_compared=21")),
    "long-count": ("stock", "records", sub("records=40 frames_compared=40", "records=41 frames_compared=41")),
    "nothing-compared": ("stock", "records", sub("frames_compared=40", "frames_compared=0")),
    "one-compared": ("stock", "records", sub("frames_compared=40", "frames_compared=1")),
    "one-not-compared": ("stock", "records", sub("not_compared=0", "not_compared=1")),
    "one-passed-over": ("stock", "records", sub("skipped=0 hash", "skipped=1 hash")),
    "no-count-left-out": ("stock", "records", sub("not_compared=0 skipped=0 ", "")),
    "no-summary": ("stock", "records", drop("psxtrace: summary")),
    "no-verifier-end": ("stock", "verifier", drop("verifier end")),
    "verifier-failed": ("stock", "verifier", sub(r"verifier end: clean \(hard_failed=0", "verifier end: failed (hard_failed=1")),
    "clean-but-failed": ("stock", "verifier", sub(r"clean \(hard_failed=0", "clean (hard_failed=1")),
    "no-gte-line": ("stock", "gte", drop("gte: records")),
    "gte-not-hashed": ("stock", "gte", sub("records=39 mismatches=0 (.*)ops_hashed=900", r"records=0 mismatches=0 \1ops_hashed=0")),
    "gte-rows-missing": ("stock", "gte", sub("records=39 (.*)skipped=0", r"records=30 \1skipped=9")),
    "gte-rows-lost": ("stock", "gte", sub("gte: records=39", "gte: records=30")),
    "gte-mismatch-without-row": ("stock", "gte", sub("mismatches=0 ops_hashed", "mismatches=1 ops_hashed")),
    "no-ratchet-line": ("stock", "tolerated", drop("ratchet: key=")),
    "ratchet-off": ("stock", "tolerated", sub("armed=1", "armed=0")),
    "other-ratchet": ("stock", "tolerated", sub("ratchet: key=strict", "ratchet: key=other")),
    "row-on-a-strict-row": ("stock", "tolerated", sub("^native-feed", "psxtrace: vbl row: 7 3 1\nnative-feed")),
    "malformed-row": ("stock", "tolerated", sub("^native-feed", "psxtrace: gte row: 7\nnative-feed")),
    "no-clock-line": ("clock", "clock", drop("vblpos delivered")),
    "clock-no-vblank": ("clock", "clock", sub("delivered=11", "delivered=0")),
    "clock-no-spu": ("clock", "clock", sub("spuq charged=22", "spuq charged=0")),
    "clock-no-register": ("clock", "clock", sub("spureg charged=33", "spureg charged=0")),
    "no-window-line": ("windows", "load-windows", drop("load windows: 3 closed")),
    "no-window-closed": ("windows", "load-windows", sub("3 closed", "0 closed")),
    "window-open": ("windows", "load-windows", sub("3 closed", "3 closed, one open at the end")),
    "no-schedule-line": ("stock", "schedule", drop("schedule: consumed")),
    "schedule-left-over": ("stock", "schedule", sub("1/1 seeds", "1/1 seeds FAILED")),
    "no-region-line": ("stock", "regions", drop("zero-change regions unjustified")),
    "constant-region": ("stock", "regions", sub("unjustified: none", "unjustified: g_Spyro")),
    "no-music-line": ("stock", "music", drop("music: summary")),
    "music-out-of-bounds": ("stock", "music", sub("reads_rt_clear=0", "reads_rt_clear=4")),
    "music-unreadable": ("stock", "music", sub("mode_rt_cleared=2 ", "")),
    "scan-failed": ("stock", "antipiracy", sub("^native-feed", "antipiracy: FAIL level scan\nnative-feed")),
    "no-watch-line": ("extras", "antipiracy", drop("s3-scan")),
    "no-feed-line": ("stock", "native-feed", drop("native-feed")),
    "nothing-fed": ("stock", "native-feed", sub("fed=40", "fed=0")),
    "no-bake": ("extras", "terrain-cache", sub("bakes=5", "bakes=0")),
    "no-filled-window": ("extras", "sector-filled", sub("engaged=2", "engaged=0")),
    "no-ident-row": ("extras", "ident-audit", drop("ident-audit")),
    "never-speculated": ("runahead", "runahead", drop("state load refused")),
    "runahead-disarmed": ("runahead", "runahead", sub("^savestate", "runahead: disarmed\nsavestate")),
    "never-presented": ("windowed", "windowed", drop("present-thread: started")),
    "no-sub-tick": ("windowed", "windowed", drop("^sub-tick")),
    "refusal-unarmed": ("windowed", "windowed", drop("write refusal armed")),
    "ram-written": ("windowed", "windowed", sub("^sub-tick", "GUEST RAM WRITTEN at 0x1\nsub-tick")),
    "guard-hit": ("windowed", "windowed", sub("hits=0", "hits=1")),
    "guard-unarmed": ("windowed", "windowed", sub("armed_presents=37", "armed_presents=0")),
    "scene-lost": ("windowed", "windowed", sub("43 scene", "44 scene")),
    "stage-lost": ("windowed", "windowed", sub("1 staged", "0 staged")),
    "nothing-re-extracted": ("re-extract", "re-extract", sub("re-extracts=9", "re-extracts=0")),
    "no-window-armed": ("re-extract", "re-extract", sub("armed_windows=9", "armed_windows=0")),
    "ram-written-headless": ("re-extract", "re-extract", sub("^headless-rex", "GUEST RAM WRITTEN at 0x1\nheadless-rex")),
}
