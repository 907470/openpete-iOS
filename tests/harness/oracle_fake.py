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
         "psxtrace: schedule: own SPU clock: 7 waits compared and 1 that lasted over no VBLANK; the distance to the recorded clock has -1 samples of room\n"
         "psxtrace: schedule: memory: @n@ records compared, 0 differ (first 0, last 0)\n")
GUARD = "subtick-view: RAM guard: armed_presents=37 armed_windows=37 hits=0\n"
FILLED = "sector-filled: windows=4 engaged=2 walks=90 notree=30 ticks=60 computes=5\n"
ROWS = {
    "stock": ({}, ""),
    "clock": ({"clock": True, "memory": True}, CLOCK),
    "windows": ({"clock": True, "memory": True, "load_windows": True},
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
    "runahead": ({"runahead": 2}, "runahead: armed: leading presentation by 2\n  1.0000 [info ] savestate: in-memory state load refused: the run is under the reference's schedule, whose position no state carries\n"),
    "cache": ({"terrain_cache": True}, "tercache: bakes=5 grow=0\n"),
    "filled": ({"sector_filled": "engaged"}, FILLED),
    "walked": ({"sector_filled": "walked"}, FILLED.replace("engaged=2", "engaged=0")),
    "watch": ({"scan_watch": True, "sector_filled": "walked"}, FILLED + "[s3-scan] watch: in-range stores=7 hits=0 (recompiler=0)\n"),
    "mods": ({"mods": True}, ""),
    "audit": ({"ident_audit": True}, "[ident-audit 7] same\n"),
    "card": ({"sector_filled": "walked", "card_left": "@card@", "card_reference": "@card@"}, FILLED + "memcard: loaded card 0 from /tmp/psx-oracle-card.x/card1.mcr\n"),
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
music: stream start: track -1 LBA 159351 chan 7 vbl 3 (at vbl 3)
music: stream start: track -1 LBA 202373 chan 11 vbl 5 (at vbl 5)
music: stream start: track -1 LBA 159351 chan 7 vbl 8 (at vbl 8)
thunks: CdRead sectors=1 buf=0x8006D264 mode=0x80 ra=0x80050758 hit=1 vbl=6
{extra}{eof}psxtrace: summary: records={n} frames_compared={n} not_compared=0 skipped=0 hash_mismatches=0 first_div_frame=0 first_non_neutral_div=none frame=0
psxtrace: zero-change regions justified (constant_ok): crt0_heap
psxtrace: zero-change regions unjustified: none
psxtrace: schedule: consumed 9/9 waited VSync rows, 3/3 reads (3 sync, 0 async), 1/1 seeds; CdSync polls: 8 answered from the reference, 6 of the reference's unmade
psxtrace: schedule: own VSync: 9 of 9 waits compared, 0 of another length (first in record 0), 1 entered just before a VBLANK, 8 of 8 returns and 13 of 13 queries compared, 0 off the first one's distance (first in record 0), 0 in flight at the end
cdrom: controller streams: 6 CdlReadS compared with the sector of the reference's CdlSetloc, 0 with none recorded
cdrom: controller stream the recording ends before: sector 164468, filter 1 7, as its last two commands say
psxtrace: schedule: CdSync polls answered otherwise by openpete: 3 of 8, digest 0x00000000000000ab
psxtrace: schedule: root counter 2: 5/5 game reads answered from the reference, 0 read(s) with no row in their record, 0 row(s) passed unread
cdrom: controller: 2 commands from the game's own code (2 replayed from the reference, 0 answered from the table); reads: 7 replayed, 0 answered by the model, 0 of the reference's unmade; library queries: 9 answered from the reference's responses, 0 of the reference's unmade, 0 left at the end
psxtrace: gte: records={i} mismatches=0 ops_hashed=900 ref_ops=900 skipped=0 mism_ops=0 mism_hash=0 mism_written=0 first_mismatch=-
psxtrace: ratchet: key=strict armed=1 gte rows=0 vbl rows=0 bursts=0; new=0 stale=0
psxtrace: verifier end: clean (hard_failed=0, CD-load transients absorbed=0, gameplay bursts=0, heal_window=600 ticks, neutral bursts=0)
{feed}input-log: slot-0 staging: 9 check(s), 0 mismatch(es), 0 buffer(s) the game reset, 1 held (no pad data: the game was shown the last pad)
delivery: held: vsync=0 charge=40 spin=0 loop=0 in-call=0; from the first record on=0; flushes=1; max taken between waits=3; max held run=40
delivery: D=0; conversions with D>0 (hits/bad): wait 104/0, query 76/0, row skip 17/0, charge target 76/0; vbl=9 device=9
cd: read complete (hit=1 vbl=7)
cd: read complete (hit=2 vbl=9)
 33.1000 [info ] log: said 0 error(s) and 0 warning(s)
 33.1500 [info ] exit: reason={reason} frames=9 key=9 key_kind=vbl elapsed_ms=1 dispatch_ok=1
openpete-exit: reason={reason} frames=9 key=9 key_kind=vbl ms=1 code=0
music: summary: stream_starts=3 mode_rt_cleared=2 reads_rt_clear=0 cd_input_frames=1
 33.2000 [info ] exit: last openpete_frame=9
"""


@functools.lru_cache
def card_file():
    """Return the path of a card that both sides left; it is removed at exit."""
    with tempfile.NamedTemporaryFile("w", suffix=".mcd", delete=False) as file:
        file.write("a card")
    atexit.register(os.unlink, file.name)
    return file.name


@functools.lru_cache
def replay_file(differs=False):
    """Return the path of a replay.txt that holds how the made-up golden is replayed, stock and clock, by its bare
    name and as one of ares, or by the run of differing() for DIFFERS; it is removed at exit."""
    with tempfile.NamedTemporaryFile("w", suffix=".txt", delete=False) as file:
        atexit.register(os.unlink, file.name)
    rows = {f"{name} {timing}": oracle_replay.read_log(differing(text(timing)) if differs else text(timing))
            for name in ("golden", "ares/golden") for timing in ("stock", "clock")}
    rows |= {f"{row} runahead 2": numbers for row, numbers in rows.items()}
    oracle_replay.write_file(file.name, rows)
    return file.name


def text(row, records=RECORDS, reached=None, golden="golden.bin", build="0" * 40, module="spyro.so"):
    """Return the log of a run of ROW with nothing wrong."""
    owes, extra = ROWS[row]
    n = records if reached is None else reached
    loaded = CLOCK_LOADED if CLOCK_LOADED in extra else ""
    return BASE.format(eof="" if reached else f"psxtrace: trace exhausted (consumed {n} records, {n} compared, 0 hash mismatches)\n", extra=extra.replace(CLOCK_LOADED, "").replace("@n@", str(n)), loaded=loaded, golden=golden, build=build, records=records, n=n, i=n - 1, module=module,
                       feed="native-feed: captures=40 fed=40 tris=1 headless=1\n" if owes.get("native_feed", True) else "",
                       reason="psxtrace-eof" if reached is None else "frame-limit")


def healthy(row="stock", records=RECORDS, reached=None, golden="golden.bin", build="0" * 40, module="spyro.so"):
    """Return (expectation, log) of a run of ROW with nothing wrong; REACHED makes it a short run asked for."""
    owes = ROWS[row][0]
    want = {"schema": 5, "game": "spyro-2", "golden": golden, "opened": golden, "golden_build": build, "reference": "ares",
            "reference_id": build, "binary": "b" * 64, "module": "c" * 64, "module_ran": "c" * 64, "disc": "d" * 64, "records": records,
            "truncate": 0 if reached is None else 9, "reach": reached or 0, "exit_code": 0, "gte": True, "tolerated": "strict", "clock": False,
            "load_windows": False, "schedule": True, "boot_waits": 1, "memory": False, "windowed": False, "mods": False, "ram_guard": False,
            "reextract": False, "native_feed": True, "terrain_cache": False, "sector_filled": "-", "runahead": 0, "scan_watch": False,
            "ident_audit": False, "card_left": "-", "card_reference": "-", "music_rt_cleared_min": 1, "music_rt_clear_max": 0,
            "constant_regions": {}, "constant_reason": "-", "allowed": [], "with": []}
    want.update({key: card_file() if value == "@card@" else value for key, value in owes.items()})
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


def complains(line, errors, warnings, before="  1.0000 "):
    """Return a fault that adds the complaint LINE after the text BEFORE, and counts ERRORS and WARNINGS at the end."""
    def spoil(log):
        """Apply it."""
        return sub("^native-feed", f"{before}{line}\nnative-feed")(sub(r"said 0 error\(s\) and 0 ", f"said {errors} error(s) and {warnings} ")(log))
    return spoil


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
    log = log.replace("mismatches=0 ops_hashed", "mismatches=1 ops_hashed").replace("hash_mismatches=0 first_div_frame=0", "hash_mismatches=5 first_div_frame=3")
    log = log.replace("compared, 0 hash mismatches", "compared, 5 hash mismatches")
    rows += "psxtrace: vbl deltas: policy=report mismatches=1; reference 3:1; openpete 1:1\n"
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
    "gte-fewer-hashed": ("stock", "gte", sub("ops_hashed=900", "ops_hashed=1")),
    "gte-reference-empty": ("stock", "gte", sub("ref_ops=900", "ref_ops=0")),
    "gte-reference-empty-and-all-differ": ("stock", "gte", sub("mismatches=0 (ops_hashed=900) ref_ops=900(.*)", r"mismatches=39 \1 ref_ops=0\2" + r"\npsxtrace: gte row: 1" * 39)),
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
    "memory-differs": ("clock", "level-memory", sub("40 records compared, 0 differ", "40 records compared, 1 differ")),
    "memory-one-not-compared": ("clock", "level-memory", sub("40 records compared, 0", "39 records compared, 0")),
    "memory-not-compared": ("clock", "level-memory", sub("40 records compared, 0", "0 records compared, 0")),
    "memory-says-nothing": ("clock", "level-memory", drop("records compared, 0 differ")),
    "memory-not-loaded": ("clock", "level-memory", drop("memory: 40 hashes")),
    "memory-line-reworded": ("clock", "level-memory", sub("memory: 40 hashes", "memory:  40 hashes")),
    "memory-one-hash-short": ("clock", "level-memory", sub("memory: 40 hashes", "memory: 39 hashes")),
    "memory-range-cut": ("clock", "replay", sub("RAM, 96 bytes", "RAM, 92 bytes")),
    "clock-no-spu": ("clock", "clock", sub("spuq charged=22", "spuq charged=0")),
    "clock-no-register": ("clock", "clock", sub("spureg charged=33", "spureg charged=0")),
    "clock-rows-not-loaded": ("clock", "replay", drop("clock replay: 14")),
    "an-error": ("stock", "complaints", complains("[error] psyx: SPU: no memory", 1, 0)),
    "a-warning": ("stock", "complaints", complains("[warn ] cd: CdReadSync left 3 sectors unread", 0, 1)),
    "an-error-behind-other-text": ("stock", "complaints", complains("[error] cd: lost", 1, 0, "native-feed: cap  1.0000 ")),
    "an-excused-error-among-others": ("stock", "complaints", complains("[error] psyx: [SPUAL_DeviceOpenThread] - audio device open: closed", 1, 0)),
    "an-error-counted-and-not-shown": ("stock", "complaints", sub("said 0 error", "said 1 error")),
    "a-warning-counted-and-not-shown": ("stock", "complaints", sub("0 warning", "1 warning")),
    "nothing-said-of-complaints": ("stock", "complaints", drop("log: said")),
    "a-held-vblank": ("stock", "delivery", sub("first record on=0", "first record on=1")),
    "a-wrong-conversion": ("stock", "delivery", sub("row skip 17/0", "row skip 17/1")),
    "nothing-said-of-held": ("stock", "delivery", drop("delivery: held")),
    "nothing-said-of-conversions": ("stock", "delivery", drop("delivery: D=")),
    "read-completed-elsewhere": ("stock", "replay", sub("hit=1 vbl=7", "hit=1 vbl=8")),
    "a-warning-for-an-error": ("stock", "complaints", complains("[warn ] cd: lost", 1, 0)),
    "a-complaint-outside-the-log": ("stock", "complaints", sub("^native-feed", "[native] postfx: pipeline build FAILED for a mod\nnative-feed")),
    "a-warning-without-a-level": ("stock", "complaints", sub("^native-feed", "[Psy-X] SPU WARNING: SpuRead exceeded\nnative-feed")),
    "a-level-of-another-form": ("stock", "complaints", complains("[warning] cd rom: read failed", 0, 0)),
    "log-cut-before-its-end": ("stock", "exit", drop("last openpete_frame")),
    "log-ends-elsewhere": ("stock", "exit", sub("last openpete_frame=9", "last openpete_frame=8")),
    "another-code-said": ("stock", "exit", sub("ms=1 code=0", "ms=1 code=2")),
    "no-end-of-the-trace": ("stock", "records", drop("trace exhausted")),
    "trace-ends-one-short": ("stock", "records", sub(r"consumed 40 records, 40", "consumed 39 records, 39")),
    "clean-with-a-failure": ("stock", "verifier", sub("^native-feed", "psxtrace:   hard fail: memory at frame=1 region=0 (x)\nnative-feed")),
    "entered-twice": ("stock", "entry", sub("^(.*game fiber: dispatching).*$", r"\g<0>\n\1 0x80000000")),
    "ratchet-counts-off": ("stock", "tolerated", sub("gte rows=0 vbl", "gte rows=1 vbl")),
    "ratchet-stale": ("stock", "tolerated", sub("stale=0", "stale=9")),
    "other-region-count": ("stock", "replay", sub("regions=1 ", "regions=2 ")),
    "music-start-elsewhere": ("stock", "replay", sub("LBA 159351", "LBA 159352")),
    "more-held-before-the-first-record": ("stock", "replay", sub("charge=40", "charge=41")),
    "two-completions-exchanged": ("stock", "replay", sub(r"^(cd: read complete \(hit=1.*)\n(cd: read complete.*)$", r"\2\n\1")),
    "completion-before-its-announcement": ("stock", "replay", lambda log: sub(r"^(cd: schedule: )", r"cd: read complete (hit=1 vbl=7)\n\1")(drop(r"cd: read complete \(hit=1")(log))),
    "completion-before-its-call": ("stock", "replay", lambda log: sub(r"^(thunks: CdRead)", r"cd: read complete (hit=1 vbl=7)\n\1")(drop(r"cd: read complete \(hit=1")(log))),
    "read-of-another-place": ("stock", "replay", sub("buf=0x8006D264", "buf=0x8006D268")),
    "read-not-called": ("stock", "replay", drop("thunks: CdRead")),
    "completion-in-another-record": ("stock", "replay", sub("hit=1 vbl=7", "hit=2 vbl=7")),
    "another-policy": ("stock", "replay", sub("^native-feed", "psxtrace: vbl deltas: policy=log\nnative-feed")),
    "a-transient-more": ("stock", "replay", lambda log: sub("transients absorbed=0", "transients absorbed=1")(
        sub("^native-feed", "psxtrace: CD-load transient absorbed: region=3 (x) ticks 0..28 (len=29, window=600)\nnative-feed")(log))),
    "another-exit-before-the-end": ("stock", "exit", sub("^native-feed", "  1.0000 [info ] exit: reason=crash frames=1\nnative-feed")),
    "hung-at-its-exit": ("stock", "exit", lambda log: log + "[psx-oracle] stopped: the run said its end and had not ended 120 s later\n"),
    "two-last-frames": ("stock", "once", sub("^native-feed", "  1.0000 [info ] exit: last openpete_frame=8\nnative-feed")),
    "mismatches-at-the-end": ("stock", "records", sub("compared, 0 hash mismatches", "compared, 9 hash mismatches")),
    "exit-before-the-verifiers-end": ("stock", "records", lambda log: sub("^(psxtrace: verifier end: )", " 33.1500 [info ] exit: reason=psxtrace-eof frames=9 key=9\n\\1")(drop(r"\[info \] exit: reason=")(log))),
    "a-line-behind-the-last": ("stock", "exit", lambda log: log + " 34.0000 [info ] cd: one more\n"),
    "end-of-the-trace-before-the-boot": ("stock", "records", lambda log: "psxtrace: trace exhausted (consumed 40 records, 40 compared, 0 hash mismatches)\n" + drop("trace exhausted")(log)),
    "not-neutral-and-none-differs": ("stock", "records", sub("first_non_neutral_div=none", "first_non_neutral_div=main_bss")),
    "music-starts-not-said": ("stock", "sums", sub("stream_starts=3", "stream_starts=2")),
    "region-beyond-the-end": ("clock", "sums", lambda log: sub("hash_mismatches=0 first_div_frame=0", "hash_mismatches=1 first_div_frame=41")(
        sub("^native-feed", "psxtrace: region row: g_Spu 1 41 41 00000000000000aa\nnative-feed")(log))),
    "staging-mismatch": ("stock", "staging", sub("9 check\\(s\\), 0 mismatch", "9 check(s), 5 mismatch")),
    "staging-nothing-checked": ("stock", "staging", sub("9 check\\(s\\), 0 mismatch", "0 check(s), 0 mismatch")),
    "nothing-said-of-staging": ("stock", "staging", drop("slot-0 staging")),
    "a-divergence-and-the-end": ("stock", "stop", complains("[error] psxtrace: DIVERGED (memory) at frame=7 region=1 (x) op=0x0000000000000001 oracle=0x0000000000000002 (record 8)", 1, 0)),
    "three-parts-failed": ("stock", "complaints", sub("^native-feed", "[rhi/vk] pipeline libraries: 33 parts (3 failed) destroyed\nnative-feed")),
    "ten-parts-failed": ("stock", "complaints", sub("^native-feed", "[rhi/vk] pipeline libraries: 33 parts (10 failed) destroyed\nnative-feed")),
    "a-complaint-before-a-line": ("stock", "complaints", sub("^native-feed", "[Psy-X] SPU WARNING: SpuRead exceeded  1.0000 [info ] cd: fine\nnative-feed")),
    "runahead-of-another-depth": ("runahead", "runahead", sub("presentation by 2", "presentation by 5")),
    "two-vblanks-held": ("stock", "delivery", sub("first record on=0", "first record on=2")),
    "a-wrong-wait": ("stock", "delivery", sub("wait 104/0", "wait 104/1")),
    "a-wrong-query": ("stock", "delivery", sub("query 76/0", "query 76/1")),
    "a-wrong-charge-target": ("stock", "delivery", sub("charge target 76/0", "charge target 76/2")),
    "region-rows-cut": ("stock", "sums", sub("hash_mismatches=0", "hash_mismatches=5")),
    "first-record-off": ("stock", "sums", sub("first_div_frame=0", "first_div_frame=3")),
    "absorbed-rows-cut": ("stock", "sums", sub("transients absorbed=0", "transients absorbed=2")),
    "gameplay-bursts-cut": ("stock", "sums", sub("gameplay bursts=0", "gameplay bursts=1")),
    "neutral-bursts-cut": ("stock", "sums", sub("neutral bursts=0", "neutral bursts=1")),
    "vblank-rows-cut": ("stock", "sums", sub("^native-feed", "psxtrace: vbl deltas: policy=report mismatches=1; reference 2:1; openpete 3:1\nnative-feed")),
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
    "own-wait-longer": ("stock", "own-vsync", sub("0 of another length", "1 of another length")),
    "own-counter-off": ("stock", "own-vsync", sub("0 off the first", "1 off the first")),
    "own-counts-cleared": ("stock", "own-vsync", lambda log: sub("13 of 13 queries", "5 of 5 queries")(sub("8 of 8 returns", "7 of 7 returns")(log))),
    "own-return-never-compared": ("stock", "own-vsync", sub("8 of 8 returns", "7 of 8 returns")),
    "own-return-in-flight-at-the-golden-end": ("stock", "own-vsync", lambda log: sub("0 in flight", "1 in flight")(sub("8 of 8 returns", "7 of 8 returns")(log))),
    "own-vsync-says-nothing": ("stock", "own-vsync", drop("own VSync")),
    "own-waits-none-owed": ("stock", "own-vsync", sub("9 of 9 waits compared", "0 of 0 waits compared")),
    "own-returns-none-owed": ("stock", "own-vsync", sub("8 of 8 returns", "0 of 0 returns")),
    "own-queries-none-owed": ("stock", "own-vsync", sub("13 of 13 queries", "0 of 0 queries")),
    "own-wait-not-compared": ("stock", "own-vsync", sub("9 of 9 waits compared", "8 of 9 waits compared")),
    "own-return-not-compared": ("stock", "own-vsync", sub("8 of 8 returns", "7 of 8 returns")),
    "own-query-not-compared": ("stock", "own-vsync", sub("13 of 13 queries", "12 of 13 queries")),
    "own-spu-off": ("clock", "own-spu-clock", sub("has -1 samples", "has -2 samples")),
    "own-spu-never-compared": ("clock", "own-spu-clock", sub("7 waits compared and 1 ", "0 waits compared and 8 ")),
    "own-spu-not-at-each-wait": ("clock", "own-spu-clock", sub("7 waits compared and 1 ", "6 waits compared and 1 ")),
    "own-spu-says-nothing": ("clock", "own-spu-clock", drop("own SPU clock")),
    "own-vsync-cut": ("stock", "own-vsync", sub(r"0 off the first one's distance \(first in record 0\)", "0 off ")),
    "own-vsync-joined": ("stock", "own-vsync", sub(r"(psxtrace: schedule: own VSync: .*) 0 off( the first.*)", r"\1 1 off\2\1 0 off\2")),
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
    "two-music-lines": ("stock", "once", sub("^(music: summary.*)$", r"\1\n\1")),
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
    "runahead-refusal-as-an-error": ("runahead", "complaints", lambda log: sub("said 0 error", "said 1 error")(sub(r"\[info \] savestate", "[error] savestate")(log))),
    "runahead-disarmed": ("runahead", "runahead", sub("^ *[0-9.]+ .info . savestate", "runahead: disarmed\nsavestate")),
    "never-presented": ("windowed", "windowed", drop("present-thread: started")),
    "no-sub-tick": ("windowed", "windowed", drop("^sub-tick")),
    "no-intermediate-scene": ("windowed", "windowed", sub("18 intermediate", "0 intermediate")),
    "refusal-unarmed": ("windowed", "windowed", drop("write refusal armed")),
    "ram-written": ("windowed", "ram-guard", sub("^sub-tick", "GUEST RAM WRITTEN at 0x1\nsub-tick")),
    "guard-hit": ("windowed", "ram-guard", sub("hits=0", "hits=1")),
    "guard-unarmed": ("windowed", "ram-guard", sub("armed_presents=37", "armed_presents=0")),
    "no-intermediate-scene-and-no-record": ("windowed", "windowed", lambda log: sub("summary: records=40", "summary: records=0")(sub("18 intermediate", "0 intermediate")(log))),
    "few-sub-ticks": ("windowed", "windowed", sub("18 intermediate", "1 intermediate")),
    "scene-lost": ("windowed", "windowed", sub("43 scene", "44 scene")),
    "stage-lost": ("windowed", "windowed", sub("1 staged", "0 staged")),
    "nothing-re-extracted": ("re-extract", "re-extract", sub("re-extracts=9", "re-extracts=0")),
    "no-view-opened": ("re-extract", "re-extract", sub("view_opens=9", "view_opens=0")),
    "no-view-restored": ("re-extract", "re-extract", sub("view_restores=9", "view_restores=0")),
    "no-span": ("re-extract", "re-extract", sub("spans=12", "spans=0")),
    "no-window-armed": ("re-extract", "re-extract", sub("armed_windows=37", "armed_windows=0")),
    "ram-written-headless": ("re-extract", "ram-guard", sub("^headless-rex", "GUEST RAM WRITTEN at 0x1\nheadless-rex")),
}
