"""Judge one row of check_shadow_player_subtick.sh from its three trace logs.

usage: shadow_player_subtick.py GAME BK2 LO HI KEYS LIMIT YAWTOL TURN LOG0 LOG05 LOG1
The statistics and the criterion are described in the harness. Exit 0 PASS,
1 FAIL or VACUOUS.
"""
import re
import sys

FAN = re.compile(r"\[shadow-fan f=(\d+)\] leg=\w+ mask=\w+ shrunk=(\d) "
                 r"yaw=([\d.]+) body=([-\d.]+) p=(\S+)")
GROUND = re.compile(r"\[shadow-ground f=(\d+)\] .* points=(\d+)")


def load(path):
    """The last fan fed per VBL: (shrunk, yaw, body, points)."""
    fans = {}
    with open(path, errors="replace") as f:
        for line in f:
            m = FAN.search(line)
            if m:
                pts = [tuple(float(c) for c in p.split(",")) for p in m[5].split(";")]
                fans[int(m[1])] = (int(m[2]), float(m[3]), float(m[4]), pts)
    return fans


def load_ground(path):
    """The VBLs whose last fan lay on see-through ground."""
    points = {}
    with open(path, errors="replace") as f:
        for line in f:
            m = GROUND.search(line)
            if m:
                points[int(m[1])] = int(m[2])
    return {f for f, n in points.items() if n > 0}


def judge_ground(grounds, lo, hi):
    """The legs both of whose ticks lie on see-through ground, and the presents between them that do not."""
    ticks = grounds[0]
    legs = [f for f in range(lo, hi + 1, 2) if f - 3 in ticks and f - 1 in ticks]
    bad = ["leg=%d alpha=%s not on the see-through ground of its two ticks" % (f, a)
           for f in legs for a, g in zip(("0", "0.5", "1"), grounds) if f not in g]
    return len(legs), bad


def wrap(d):
    """A difference of two byte-angles by the shorter way round."""
    return (d + 128.0) % 256.0 - 128.0


def length(p):
    return sum(c * c for c in p) ** 0.5


def apart(a, b):
    """The largest distance between two rings' matching points."""
    return max(length([x - y for x, y in zip(p, q)]) for p, q in zip(a, b))


def rescaled(fan, shrunk):
    """A fan's points at another tick's three-quarter scale."""
    if fan[0] == shrunk:
        return fan[3]
    k = 0.75 if shrunk else 4.0 / 3.0
    return [tuple(c * k for c in p) for p in fan[3]]


def judge(logs, lo, hi, limit, yawtol, turn):
    """Every leg's figures: a dict of the worst values, the counts and the failures."""
    a0, ah, a1 = logs
    r = dict(legs=0, turning=0, tied=0, snaps=0, start=0.0, between=0.0, yaw=0.0, end=0.0, bad=[])
    for f in range(lo, hi + 1, 2):
        try:
            prev, tick, s, m, e = a0[f - 3], a0[f - 1], a0[f], ah[f], a1[f]
        except KeyError as k:
            r["bad"].append("leg=%d no fan at VBL %s" % (f, k))
            continue
        r["legs"] += 1
        r["turning"] += abs(wrap(tick[2] - prev[2])) >= turn
        r["snaps"] += prev[0] != tick[0]
        before = rescaled(prev, tick[0])
        start, end = apart(s[3], before), apart(e[3], tick[3])
        mid = max(abs(length(p) - (length(a) + length(b)) / 2)
                  for p, a, b in zip(m[3], before, tick[3]))
        step, own = wrap(tick[1] - prev[1]), wrap(m[1] - prev[1])
        yaw = abs(own - step / 2)
        if abs(step - wrap(tick[2] - prev[2])) <= yawtol:
            r["tied"] += 1
            yaw = max(yaw, abs(own - wrap(m[2] - prev[2])))
        for k, v, bound in (("start", start, limit), ("between", mid, limit),
                            ("yaw", yaw, yawtol), ("end", end, 0.0)):
            r[k] = max(r[k], v)
            if v > bound:
                r["bad"].append("leg=%d %s=%.2f over %.2f%s" % (f, k, v, bound,
                                " snap" if prev[0] != tick[0] else ""))
    return r


def main(argv):
    game, bk2, lo, hi, keys, limit, yawtol, turn = argv[1:9]
    want = dict(kv.split("=", 1) for kv in keys.split())
    r = judge([load(p) for p in argv[9:12]], int(lo), int(hi), float(limit), float(yawtol), float(turn))
    head = "[shadow-player-subtick] game=%s bk2=%s legs=%d turning=%d tied=%d snaps=%d" % (
        game, bk2, r["legs"], r["turning"], r["tied"], r["snaps"])
    ground, missing = judge_ground([load_ground(p) for p in argv[9:12]], int(lo), int(hi))
    r["bad"] += missing
    head += " ground=%d" % ground
    if (r["legs"] == 0 or r["turning"] < int(want["turns"]) or r["snaps"] != int(want["snaps"])
            or ground < int(want.get("ground", 0))):
        print("%s VACUOUS: the row asks for %s" % (head, keys))
        return 1
    print("%s start=%.2f between=%.2f yaw=%.3f end=%.2f verdict=%s" % (
        head, r["start"], r["between"], r["yaw"], r["end"], "FAIL" if r["bad"] else "PASS"))
    for b in r["bad"][:40]:
        print("[shadow-player-subtick]   " + b)
    return 1 if r["bad"] else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
