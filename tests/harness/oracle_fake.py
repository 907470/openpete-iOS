"""A made-up openpete run for the tests of the oracle gate and its callers.

`healthy(row)` is the expectation and the log of a run with nothing wrong, for
each kind of row the gate has; SPOILS are the faults a run can have, each one
change to that log. A log line has the wording openpete prints."""
import atexit
import functools
import os
import re
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import oracle_replay  # noqa: E402
import oracle_tolerated  # noqa: E402

RECORDS = 40

# What each kind of row owes beyond the stock row, and the lines that show it.
CLOCK_LOADED = "psxtrace: clock replay: 14 in-work VBLANK rows (3 at a load), 22 libspu rows, 33 SPU register rows (0 unlinked)\n"
CLOCK_LOADED += "psxtrace: schedule: memory: 40 hashes over 2 pieces of RAM, 96 bytes\n"
CLOCK = (CLOCK_LOADED + "psxtrace: clock: vblpos delivered=11 covered=2 late=1 skipped=0 pending=0 of 14;"
         " spuq charged=22 unmatched=1 unmade=0 of 22; key-on rows before the SPU clock's seed=0 (seed tick 1);"
         " spureg charged=33 of 33; vblpos read rows=0 loads counted=0 delivered=0\n"
         "psxtrace: clock: late rows whose target the reference had entered before the wait: 0 of 1\n"
         "psxtrace: schedule: memory: @n@ records compared, 0 differ (first 0, last 0)\n")
GUARD = "subtick-view: RAM guard: armed_presents=37 armed_windows=37 hits=0\n"
FILLED = "sector-filled: windows=4 engaged=2 walks=90 notree=30 ticks=60 computes=5\n"
ROWS = {
    "stock": ({}, ""),
    "clock": ({"clock": True}, CLOCK),
    "windows": ({"clock": True, "load_windows": True},
                "psxtrace: load windows: 3 closed; regions differed up to 22 of 32 VBLs past a read's end (record 7)\n" + CLOCK),
    "psycross": ({"native_feed": False}, ""),
    "windowed": ({"windowed": True, "ram_guard": True},
                 "present-ram: write refusal armed: the present thread resolves guest RAM read-only\n"
                 "present-thread: started: eager scenes present on their own targets\n"
                 "present-thread: 37 scene(s) presented, 1 refused by the swapchain, 1 render(s) refused, 1 staged frame(s) discarded;"
                 " 2 presented late (3.8 ms mean, 59.9 ms max), 1 dropped to drain the queue; 18 intermediate scene(s) presented\n"
                 "scene-ring: 43 scene(s) published, 40 presented, 2 superseded unpresented, 0 refused (ring full)\n"
                 "sub-tick: 18 re-extract(s) presented: 18 eager, 0 inline\n" + GUARD),
    "re-extract": ({"reextract": True, "ram_guard": True}, "headless-rex: re-extracts=9 view_opens=9 view_restores=9 spans=12\n" + GUARD),
    "runahead": ({"runahead": 2}, "runahead: armed: leading presentation by 2\nsavestate: in-memory state load refused\n"),
    "cache": ({"terrain_cache": True}, "tercache: bakes=5 grow=0\n"),
    "filled": ({"sector_filled": "engaged"}, FILLED),
    "walked": ({"sector_filled": "walked"}, FILLED.replace("engaged=2", "engaged=0")),
    "watch": ({"scan_watch": True, "sector_filled": "walked"}, FILLED + "[s3-scan] watch: in-range stores=7 hits=0 (recompiler=0)\n"),
    "audit": ({"ident_audit": True}, "[ident-audit 7] same\n"),
    "card": ({"sector_filled": "walked", "card_left": "a card whose capture exported none"}, FILLED + "memcard: loaded card 0 from /tmp/psx-oracle-card.x/card1.mcr\n"),
}

BASE = """boot: PSX EXE: pc=0x8005478C gp=0
psxtrace: opened {golden}: v2 frames={records} regions=1 flags=0x3c has_ram=0 anchor_pc=0x80010200 table=0x1 build={build}
psxtrace: ratchet: strict, every differing row fails
recomp: shared recomp module attached: {module}
cdrom: controller replay: 12 commands, 30 interrupts, 7 reads by the game's own code from {golden}.cdirq
{loaded}psxtrace: schedule: 5 game reads of root counter 2
psxtrace: schedule: 9 waited VSync rows and 4 queries, 3 reads, 1 seeds
psxtrace: gte: {records} reference rows from {golden}.gte
psxtrace: anchor armed: PC=0x80010200 hit=1
boot: game fiber: dispatching 0x8005478C
cd: schedule: 1-sector read charged to reference VBLANK 7 synchronously
thunks: schedule: srand(0x000017EE) replaces the game's 0x00004876
{extra}psxtrace: summary: records={n} frames_compared={n} not_compared=0 skipped=0 hash_mismatches=0 first_div_frame=0 first_non_neutral_div=none frame=0
psxtrace: zero-change regions justified (constant_ok): crt0_heap
psxtrace: zero-change regions unjustified: none
psxtrace: schedule: consumed 9/9 waited VSync rows, 3/3 reads (3 sync, 0 async), 1/1 seeds; CdSync polls: 8 answered from the reference, 6 of the reference's unmade
cdrom: controller streams: 6 CdlReadS compared with the sector of the reference's CdlSetloc, 0 with none recorded
cdrom: controller stream the recording ends before: sector 164468, filter 1 7, as its last two commands say
psxtrace: schedule: CdSync polls answered otherwise by openpete: 3 of 8, digest 0x00000000000000ab
psxtrace: schedule: root counter 2: 5/5 game reads answered from the reference, 0 read(s) with no row in their record, 0 row(s) passed unread
cdrom: controller: 2 commands from the game's own code (2 replayed from the reference, 0 answered from the table); reads: 7 replayed, 0 answered by the model, 0 of the reference's unmade; library queries: 9 answered from the reference's responses, 0 of the reference's unmade, 0 left at the end
psxtrace: gte: records={i} mismatches=0 ops_hashed=900 ref_ops=900 skipped=0 mism_ops=0 mism_hash=0 mism_written=0 first_mismatch=-
psxtrace: ratchet: key=strict armed=1 gte rows=0 vbl rows=0 bursts=0; new=0 stale=0
psxtrace: verifier end: clean (hard_failed=0, CD-load transients absorbed=0, gameplay bursts=0, heal_window=600 ticks, neutral bursts=0)
{feed}openpete-exit: reason={reason} frames=9 key=9 key_kind=vbl ms=1 code=0
music: summary: stream_starts=3 mode_rt_cleared=2 reads_rt_clear=0 cd_input_frames=1
"""


@functools.lru_cache
def replay_file(differs=False):
    """Return the path of a replay.txt that holds how the made-up golden is replayed, stock and clock, as the earlier
    reference's and as one of ares, or by the run of differing() for DIFFERS; it is removed at exit."""
    with tempfile.NamedTemporaryFile("w", suffix=".txt", delete=False) as file:
        atexit.register(os.unlink, file.name)
    rows = {f"{name} {timing}": oracle_replay.read_log(differing(text(timing)) if differs else text(timing))
            for name in ("golden", "ares/golden") for timing in ("stock", "clock")}
    oracle_replay.write_file(file.name, rows)
    return file.name


def text(row, records=RECORDS, reached=None, golden="golden.bin", build="0" * 40, module="spyro.so"):
    """Return the log of a run of ROW with nothing wrong."""
    owes, extra = ROWS[row]
    n = records if reached is None else reached
    loaded = CLOCK_LOADED if CLOCK_LOADED in extra else ""
    return BASE.format(extra=extra.replace(CLOCK_LOADED, "").replace("@n@", str(n)), loaded=loaded, golden=golden, build=build, records=records, n=n, i=n - 1, module=module,
                       feed="native-feed: captures=40 fed=40 tris=1 headless=1\n" if owes.get("native_feed", True) else "",
                       reason="psxtrace-eof" if reached is None else "frame-limit")


def healthy(row="stock", records=RECORDS, reached=None, golden="golden.bin", build="0" * 40, module="spyro.so"):
    """Return (expectation, log) of a run of ROW with nothing wrong; REACHED makes it a short run asked for."""
    owes = ROWS[row][0]
    want = {"schema": 4, "game": "spyro-2", "golden": golden, "opened": golden, "golden_build": build, "reference": "ares",
            "reference_id": build, "binary": "b" * 64, "module": "c" * 64, "module_ran": "c" * 64, "disc": "d" * 64, "records": records,
            "truncate": 0 if reached is None else 100, "reach": reached or 0, "exit_code": 0, "gte": True, "tolerated": "strict", "clock": False,
            "load_windows": False, "schedule": True, "windowed": False, "ram_guard": False,
            "reextract": False, "native_feed": True, "terrain_cache": False, "sector_filled": "-", "runahead": 0, "scan_watch": False,
            "ident_audit": False, "card_left": "-", "card_reference": "-", "music_rt_cleared_min": 1, "music_rt_clear_max": 0,
            "constant_regions": {}, "constant_reason": "-", "allowed": [], "with": []}
    want.update(owes)
    want["replay"] = f"{replay_file()}:golden {'clock' if want['clock'] else 'stock'}"
    return want, text(row, records, reached, golden, build, module)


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
    "regions": "spu_voice_table 5 3 19 00000000000000ee",
}


def differing(log):
    """Return LOG with the rows of DIFFERS, as a run held to a list `golden` has them."""
    rows = "".join(f"psxtrace: {word} row: {DIFFERS[cls]}\n" for cls, word in oracle_tolerated.LOG_WORD.items())
    log = log.replace("mismatches=0 ops_hashed", "mismatches=1 ops_hashed")
    return log.replace("psxtrace: ratchet: key=strict armed=1 gte rows=0 vbl rows=0 bursts=0",
                       rows + "psxtrace: ratchet: key=golden armed=1 gte rows=1 vbl rows=1 bursts=1")


# name -> (row, the check that must object, the fault)
SPOILS = {
    "no-entry": ("stock", "entry", drop("game fiber")),
    "other-entry": ("stock", "entry", sub("dispatching 0x8005478C", "dispatching 0x80054784")),
    "no-golden-opened": ("stock", "golden", drop("psxtrace: opened")),
    "other-golden": ("stock", "golden", sub(r"opened (\S+): v2", r"opened \1x: v2")),
    "other-golden-id": ("stock", "golden", sub(r" build=(\S+)$", r" build=\1f")),
    "other-golden-count": ("stock", "golden", sub("frames=40 regions", "frames=39 regions")),
    "two-goldens": ("stock", "golden", sub("^(psxtrace: opened .*)$", r"\1\n\1")),
    "engaged-unasked": ("stock", "asked", sub("^native-feed", "headless-rex: re-extracts=9\nnative-feed")),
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
    "gte-reference-empty": ("stock", "gte", sub("ref_ops=900", "ref_ops=0")),
    "gte-one-skipped": ("stock", "gte", sub("records=39 (.*)skipped=0", r"records=38 \1skipped=1")),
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
    "clock-sum-off": ("clock", "clock", sub("delivered=11 covered=2", "delivered=10 covered=2")),
    "clock-left-over": ("clock", "clock", sub("late=1 skipped=0 pending=0", "late=0 skipped=0 pending=1")),
    "clock-skipped": ("clock", "clock", sub("late=1 skipped=0", "late=0 skipped=1")),
    "clock-call-lost": ("clock", "clock", sub("unmade=0 of 22", "unmade=0 of 23")),
    "clock-access-not-made": ("clock", "tolerated", sub("spureg charged=33 of 33", "spureg charged=32 of 33")),
    "clock-call-not-made": ("clock", "tolerated", sub("charged=22 unmatched=1 unmade=0", "charged=21 unmatched=1 unmade=1")),
    "clock-one-more-covered": ("clock", "replay", sub("delivered=11 covered=2", "delivered=10 covered=3")),
    "clock-one-more-late": ("clock", "replay", sub("delivered=11 covered=2 late=1", "delivered=10 covered=2 late=2")),
    "clock-one-more-unmatched": ("clock", "replay", sub("unmatched=1", "unmatched=2")),
    "late-row-missed": ("clock", "replay", sub("before the wait: 0 of 1", "before the wait: 1 of 1")),
    "memory-differs": ("clock", "records", sub("40 records compared, 0 differ", "40 records compared, 1 differ")),
    "memory-one-not-compared": ("clock", "records", sub("40 records compared, 0", "39 records compared, 0")),
    "memory-not-compared": ("clock", "records", sub("40 records compared, 0", "0 records compared, 0")),
    "memory-says-nothing": ("clock", "records", drop("records compared, 0 differ")),
    "memory-not-loaded": ("clock", "replay", drop("memory: 40 hashes")),
    "memory-range-cut": ("clock", "replay", sub("RAM, 96 bytes", "RAM, 92 bytes")),
    "clock-no-spu": ("clock", "clock", sub("spuq charged=22", "spuq charged=0")),
    "clock-no-register": ("clock", "clock", sub("spureg charged=33", "spureg charged=0")),
    "clock-rows-not-loaded": ("clock", "replay", drop("clock replay: 14")),
    "no-module": ("stock", "module", drop("module attached")),
    "two-modules": ("stock", "module", sub("^(recomp: shared .*)$", r"\1\n\1")),
    "replay-line-twice": ("stock", "replay", sub("^(psxtrace: schedule: 5 game .*)$", r"\1\n\1")),
    "replay-line-new": ("stock", "replay", sub("^(psxtrace: schedule: 5 game .*)$", r"\1\npsxtrace: schedule: 1 CdSync poll rows")),
    "sidecar-not-loaded": ("stock", "replay", drop("schedule: 5 game reads")),
    "controller-not-loaded": ("stock", "replay", drop("controller replay: ")),
    "sidecar-cut": ("stock", "replay", sub("12 commands", "11 commands")),
    "no-anchor": ("stock", "replay", drop("anchor armed")),
    "waits-one-of-one": ("stock", "replay", sub("consumed 9/9", "consumed 1/1")),
    "waits-none-of-none": ("stock", "replay", sub("consumed 9/9", "consumed 0/0")),
    "library-query-unmade": ("stock", "replay", sub("9 answered from the reference's responses, 0 of", "8 answered from the reference's responses, 1 of")),
    "polls-one-more-unmade": ("stock", "replay", sub("reference, 6 of", "reference, 7 of")),
    "polls-one-fewer-answered": ("stock", "replay", sub("polls: 8 answered", "polls: 7 answered")),
    "stream-with-none-recorded": ("stock", "replay", sub("CdlSetloc, 0 with", "CdlSetloc, 1 with")),
    "stream-not-compared": ("stock", "replay", sub("streams: 6 CdlReadS", "streams: 5 CdlReadS")),
    "stream-at-the-end-elsewhere": ("stock", "replay", sub("sector 164468", "sector 164467")),
    "stream-at-the-end-gone": ("stock", "replay", drop("stream the recording ends before")),
    "gte-one-command-fewer": ("stock", "replay", sub("ops_hashed=900", "ops_hashed=899")),
    "disc-read-elsewhere": ("stock", "replay", sub("VBLANK 7 sync", "VBLANK 8 sync")),
    "srand-argument-changed": ("stock", "replay", sub("game's 0x00004876", "game's 0x00004877")),
    "srand-argument-new": ("stock", "replay", sub("^native-feed", "thunks: schedule: srand(0x000004D2) replaces the game's 0x000004D3\nnative-feed")),
    "cdsync-answers-more-differ": ("stock", "replay", sub("by openpete: 3 of 8", "by openpete: 4 of 8")),
    "cdsync-answers-other": ("stock", "replay", sub("digest 0x00000000000000ab", "digest 0x00000000000000ac")),
    "disc-read-gone": ("stock", "replay", drop("cd: schedule: 1-sector")),
    "failed-end-before-a-clean-one": ("stock", "once", sub("^(psxtrace: verifier end: )", r"\1failed (hard_failed=1)\n\1")),
    "two-exits": ("stock", "once", sub("^(openpete-exit: reason=)", r"\1crash\n\1")),
    "two-music-lines": ("stock", "once", sub("^(music: .*)$", r"\1\n\1")),
    "watch-unasked": ("stock", "asked", sub("^native-feed", "[s3-scan] watch: in-range stores=0 hits=0 (recompiler=0)\nnative-feed")),
    "no-window-line": ("windows", "load-windows", drop("load windows: 3 closed")),
    "windows-without-list": ("windows", "tolerated", sub("^native-feed", "psxtrace: region row: g_Spu 1 2 2 00000000000000aa\nnative-feed")),
    "no-window-closed": ("windows", "load-windows", sub("3 closed", "0 closed")),
    "window-open": ("windows", "load-windows", sub("3 closed", "3 closed, one open at the end")),
    "no-schedule-line": ("stock", "schedule", drop("schedule: consumed")),
    "schedule-failed": ("stock", "schedule", sub("1/1 seeds", "1/1 seeds FAILED")),
    "controller-read-modelled": ("stock", "schedule", sub("7 replayed, 0 answered", "6 replayed, 1 answered")),
    "controller-read-left": ("stock", "schedule", sub("model, 0 of the reference's unmade; library", "model, 1 of the reference's unmade; library")),
    "controller-command-from-table": ("stock", "schedule", sub("0 answered from the table", "1 answered from the table")),
    "controller-says-nothing": ("stock", "schedule", drop("cdrom: controller: ")),
    "counter-read-without-row": ("stock", "schedule", sub("0 read\\(s\\) with no row", "1 read(s) with no row")),
    "counter-row-unread": ("stock", "schedule", sub("0 row\\(s\\) passed", "1 row(s) passed")),
    "schedule-wait-left": ("stock", "schedule", sub("9/9 waited", "8/9 waited")),
    "schedule-read-left": ("stock", "schedule", sub("3/3 reads", "3/4 reads")),
    "schedule-seed-left": ("stock", "schedule", sub("1/1 seeds", "1/2 seeds")),
    "no-region-line": ("stock", "regions", drop("zero-change regions unjustified")),
    "constant-region": ("stock", "regions", sub("unjustified: none", "unjustified: g_Spyro")),
    "no-music-line": ("stock", "music", drop("music: summary")),
    "music-out-of-bounds": ("stock", "music", sub("reads_rt_clear=0", "reads_rt_clear=4")),
    "music-too-few": ("stock", "music", sub("mode_rt_cleared=2", "mode_rt_cleared=0")),
    "music-unreadable": ("stock", "music", sub("mode_rt_cleared=2 ", "")),
    "scan-failed": ("stock", "antipiracy", sub("^native-feed", "antipiracy: FAIL level scan\nnative-feed")),
    "card-never-loaded": ("card", "card", drop("memcard: loaded card")),
    "never-walked": ("walked", "sector-filled", sub("walks=90", "walks=0")),
    "never-computed": ("walked", "sector-filled", sub("computes=5", "computes=0")),
    "watch-hit": ("watch", "antipiracy", sub("hits=0 \\(", "hits=2 (")),
    "no-watch-line": ("watch", "antipiracy", drop("s3-scan")),
    "no-feed-line": ("stock", "native-feed", drop("native-feed")),
    "nothing-fed": ("stock", "native-feed", sub("fed=40", "fed=0")),
    "no-bake": ("cache", "terrain-cache", sub("bakes=5", "bakes=0")),
    "no-filled-window": ("filled", "sector-filled", sub("engaged=2", "engaged=0")),
    "no-ident-row": ("audit", "ident-audit", drop("ident-audit")),
    "guard-unarmed-re-extract": ("re-extract", "ram-guard", sub("armed_presents=37", "armed_presents=0")),
    "never-speculated": ("runahead", "runahead", drop("state load refused")),
    "runahead-disarmed": ("runahead", "runahead", sub("^savestate", "runahead: disarmed\nsavestate")),
    "never-presented": ("windowed", "windowed", drop("present-thread: started")),
    "no-sub-tick": ("windowed", "windowed", drop("^sub-tick")),
    "no-intermediate-scene": ("windowed", "windowed", sub("18 intermediate", "0 intermediate")),
    "refusal-unarmed": ("windowed", "windowed", drop("write refusal armed")),
    "ram-written": ("windowed", "ram-guard", sub("^sub-tick", "GUEST RAM WRITTEN at 0x1\nsub-tick")),
    "guard-hit": ("windowed", "ram-guard", sub("hits=0", "hits=1")),
    "guard-unarmed": ("windowed", "ram-guard", sub("armed_presents=37", "armed_presents=0")),
    "scene-lost": ("windowed", "windowed", sub("43 scene", "44 scene")),
    "stage-lost": ("windowed", "windowed", sub("1 staged", "0 staged")),
    "nothing-re-extracted": ("re-extract", "re-extract", sub("re-extracts=9", "re-extracts=0")),
    "no-view-opened": ("re-extract", "re-extract", sub("view_opens=9", "view_opens=0")),
    "no-view-restored": ("re-extract", "re-extract", sub("view_restores=9", "view_restores=0")),
    "no-span": ("re-extract", "re-extract", sub("spans=12", "spans=0")),
    "no-window-armed": ("re-extract", "re-extract", sub("armed_windows=37", "armed_windows=0")),
    "ram-written-headless": ("re-extract", "ram-guard", sub("^headless-rex", "GUEST RAM WRITTEN at 0x1\nheadless-rex")),
}
