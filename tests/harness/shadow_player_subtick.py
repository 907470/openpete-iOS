"""Judge one row of check_shadow_player_subtick.sh from its three trace logs.

usage: shadow_player_subtick.py GAME BK2 LO HI KEYS LIMIT YAWTOL TURN LOG0 LOG05 LOG1 [HALFTOL]
With HALFTOL the runs drew the ellipse and its outline is judged instead of the
ring. The statistics and the criterion are described in the harness. Exit 0 PASS,
1 FAIL or VACUOUS.
"""
import math
import re
import sys

FAN = re.compile(r"\[shadow-fan f=(\d+)\] leg=\w+ mask=\w+ shrunk=(\d) "
                 r"yaw=([\d.]+) body=([-\d.]+) p=(\S+)(?:.* ell=(\S+))?")
GROUND = re.compile(r"\[shadow-ground f=(\d+)\] .* points=(\d+)")


def load(path):
    """The last fan fed per VBL: (shrunk, yaw, body, points, ellipse or None)."""
    fans = {}
    with open(path, errors="replace") as f:
        for line in f:
            m = FAN.search(line)
            if m:
                pts = [tuple(float(c) for c in p.split(",")) for p in m[5].split(";")]
                ell = m[6] and [float(c) for c in m[6].split(",")]
                fans[int(m[1])] = (int(m[2]), float(m[3]), float(m[4]), pts, ell)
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


def outline(ell, scale=1.0):
    """How far an ellipse reaches from the anchor in 32 directions, and its area.

    The reach does not depend on which two half axes the engine chose."""
    a, b, c, d, x, y = ell[:6]
    det = a * d - b * c
    m = (d / det, -b / det, -c / det, a / det)
    reach = []
    for k in range(32):
        u, v = math.cos(math.pi * k / 16), math.sin(math.pi * k / 16)
        reach.append(scale * (x * u + y * v + math.hypot(m[0] * u + m[2] * v, m[1] * u + m[3] * v)))
    return reach, math.pi * scale * scale / abs(det)


def ring_outline(pts):
    """outline() of the ellipse with the area, centroid and second moments of a ring on the ground."""
    n = len(pts)
    edge = [(pts[k], pts[(k + 1) % n]) for k in range(n)]
    w = [p[0] * q[1] - q[0] * p[1] for p, q in edge]
    twice = sum(w)
    cx = sum((p[0] + q[0]) * k for (p, q), k in zip(edge, w)) / (3 * twice)
    cy = sum((p[1] + q[1]) * k for (p, q), k in zip(edge, w)) / (3 * twice)
    xx = xy = yy = 0.0
    for p, q in edge:
        x0, y0, x1, y1 = p[0] - cx, p[1] - cy, q[0] - cx, q[1] - cy
        k = (x0 * y1 - x1 * y0) / twice
        xx += k * (x0 * x0 + x0 * x1 + x1 * x1)
        yy += k * (y0 * y0 + y0 * y1 + y1 * y1)
        xy += k * (x0 * y1 + 2 * x0 * y0 + 2 * x1 * y1 + x1 * y0) / 2
    scale = abs(twice) / 2 / math.pi / math.sqrt(xx * yy - xy * xy)
    reach = []
    for i in range(32):
        u, v = math.cos(math.pi * i / 16), math.sin(math.pi * i / 16)
        reach.append(cx * u + cy * v + math.sqrt(scale * (xx * u * u + 2 * xy * u * v + yy * v * v)))
    return reach, abs(twice) / 2


def off(a, b):
    """The largest difference between two outlines' reaches."""
    return max(abs(x - y) for x, y in zip(a[0], b[0]))


def judge_ellipse(logs, lo, hi, limit, halftol, turn):
    """judge() for the ellipse: its outline against the ring's and the two ticks'."""
    a0, ah, a1 = logs
    r = dict(legs=0, turning=0, tied=0, snaps=0, fit=0.0, start=0.0, half=0.0, area=0.0, dark=0.0, end=0.0, bad=[])
    for f in range(lo, hi + 1, 2):
        fans = [log.get(k) for log, k in ((a0, f - 3), (a0, f - 1), (a0, f), (ah, f), (a1, f))]
        if not all(x and x[4] for x in fans):
            r["bad"].append("leg=%d no ellipse at VBL %d to %d" % (f, f - 3, f))
            continue
        prev, tick, s, m, e = fans
        r["legs"] += 1
        r["turning"] += abs(wrap(tick[2] - prev[2])) >= turn
        snap = prev[0] != tick[0]
        r["snaps"] += snap
        k = 1.0 if not snap else 0.75 if tick[0] else 4.0 / 3.0
        before, now, mid = outline(prev[4], k), outline(tick[4]), outline(m[4])
        mean = (before[1] + now[1]) / 2
        # the darkest point is the anchor unless the ellipse's rim is too near it
        dark = max(math.hypot(x[4][0] * x[4][4] + x[4][1] * x[4][5] + x[4][6],
                              x[4][2] * x[4][4] + x[4][3] * x[4][5] + x[4][7])
                   for x in fans if math.hypot(x[4][6], x[4][7]) < 0.899) if any(
                       math.hypot(x[4][6], x[4][7]) < 0.899 for x in fans) else 0.0
        for key, v, bound in (("fit", max(off(before, ring_outline(rescaled(prev, tick[0]))),
                                          off(now, ring_outline(tick[3]))), limit),
                              ("start", off(outline(s[4]), before), limit),
                              ("half", off(mid, ring_outline(m[3])), halftol),
                              ("area", abs(mid[1] / mean - 1.0) * 100, 2.0),
                              ("dark", dark, 0.001),
                              ("end", off(outline(e[4]), now), 0.01)):
            r[key] = max(r[key], v)
            if v > bound:
                r["bad"].append("leg=%d %s=%.3f over %.3f%s" % (f, key, v, bound, " snap" if snap else ""))
    return r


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
    logs = [load(p) for p in argv[9:12]]
    high = len(argv) > 12
    r = (judge_ellipse(logs, int(lo), int(hi), float(limit), float(argv[12]), float(turn)) if high else
         judge(logs, int(lo), int(hi), float(limit), float(yawtol), float(turn)))
    ground, missing = judge_ground([load_ground(p) for p in argv[9:12]], int(lo), int(hi))
    r["bad"] += missing
    head = "[shadow-player-subtick] game=%s bk2=%s%s legs=%d turning=%d tied=%d snaps=%d ground=%d" % (
        game, bk2, " quality=high" if high else "", r["legs"], r["turning"], r["tied"], r["snaps"], ground)
    if (r["legs"] == 0 or r["turning"] < int(want["turns"]) or r["snaps"] != int(want["snaps"])
            or ground < int(want.get("ground", 0))):
        print("%s VACUOUS: the row asks for %s" % (head, keys))
        return 1
    keys = ("fit", "start", "half", "area", "dark", "end") if high else ("start", "between", "yaw", "end")
    print("%s %s verdict=%s" % (head, " ".join("%s=%.*f" % (k, 3 if high or k == "yaw" else 2, r[k]) for k in keys),
                                "FAIL" if r["bad"] else "PASS"))
    for b in r["bad"][:40]:
        print("[shadow-player-subtick]   " + b)
    return 1 if r["bad"] else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
