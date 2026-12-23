"""Score a board playback test from the board's console log.

python score_playback.py board.log schedule.csv [--start-ms N] [--out DIR]

Alignment never looks at the cry results:
 - if the log lines carry a level (lvl=-48.2), the start marker's on/off pattern is searched in the level;
   the end marker is searched too and gives the clock drift;
 - otherwise give --start-ms: the board time [ms] when the first tone of the start marker began.
A trial with too few log lines is "NO DATA". It is listed, left out of the matrix and never guessed.
"""
import argparse, csv, json, os, re, sys
import numpy as np

# ---- change these if the firmware prints something else ----
LINE = re.compile(r"\[\s*(?P<ms>\d+)\s*\]\s*cry\s+p=(?P<p>[\d.]+)(?:.*?\b(?:lvl|level)=(?P<lvl>-?[\d.]+))?.*?\bstate=(?P<state>\w+)")
EVENT = re.compile(r"CRYEVT\s+id=(?P<id>\S+)\s+t_ms=(?P<ms>\d+)")
CRYING = {"crying", "2"}
PERIOD_MS = 512      # one result every 512 ms
TAIL_MS = 2500       # a detection may come up to this long after the clip ends (window 2.0 s + one step)
MIN_COVER = 0.8      # share of expected log lines a trial needs
MARK = [(1, 2.0), (0, 1.0), (1, 1.0), (0, 2.0), (1, 2.0)]   # same as make_playlist.py
# -------------------------------------------------------------

def parse(path):
    L, ev, junk = [], [], 0
    for s in open(path, encoding="utf8", errors="replace"):
        m = LINE.search(s); e = EVENT.search(s)
        if m: L.append((int(m["ms"]), float(m["p"]), None if m["lvl"] is None else float(m["lvl"]), m["state"].lower()))
        if e: ev.append((int(e["ms"]), e["id"]))
    for a, b in zip(L, L[1:]):
        if b[0] < a[0]: sys.exit("board time goes backwards (%d -> %d ms): the board restarted. Score the parts separately." % (a[0], b[0]))
    return L, ev

def find_marker(L, lo, hi):
    """start time (ms) of the marker pattern in the level, searched between lo and hi; None if not clear"""
    if not L or any(l[2] is None for l in L): return None, 0
    t = np.array([l[0] for l in L], float); v = np.array([l[2] for l in L]); best = (None, 0)
    edges = np.cumsum([0] + [s for _, s in MARK]) * 1000; on = [m[0] for m in MARK]
    for s in np.arange(lo, hi, 50.0):
        k = (t > s - 3000) & (t < s + edges[-1] + 3000)
        if k.sum() < 0.8 * (edges[-1] + 6000) / PERIOD_MS: continue
        exp = []
        for x in t[k]:   # each level covers the PERIOD_MS before its line: share of that time with tone on
            exp.append(sum(max(0, min(x, s + edges[i + 1]) - max(x - PERIOD_MS, s + edges[i])) for i in range(len(on)) if on[i]) / PERIOD_MS)
        a = np.array(exp); b = v[k]
        if b.std() < 3: continue
        if best[1] >= 0.8 and s > best[0] + 4000: break      # first marker wins, the end marker looks the same
        c = np.corrcoef(a, b)[0, 1]
        if c > best[1]: best = (s, c)
    return best if best[1] >= 0.8 else (None, best[1])

def main():
    ap = argparse.ArgumentParser(); ap.add_argument("log"); ap.add_argument("schedule"); ap.add_argument("--start-ms", type=float); ap.add_argument("--out", default=".")
    a = ap.parse_args(); L, ev = parse(a.log); S = list(csv.DictReader(open(a.schedule, encoding="utf8")))
    if not L: sys.exit("no 'cry p=' lines in the log: check LINE at the top of this script")
    m0 = float(next(r for r in S if r["trial"] == "MARK_START")["start_s"]) * 1000; m1 = float(next(r for r in S if r["trial"] == "MARK_END")["start_s"]) * 1000
    drift = 1.0; how = "--start-ms"
    if a.start_ms is not None: t0 = a.start_ms
    else:
        t0, c = find_marker(L, L[0][0] - 1000, min(L[-1][0], L[0][0] + 600000))
        if t0 is None: sys.exit("start marker not found (best match %.2f). Use --start-ms." % c)
        how = "start marker in level, match %.2f" % c
    e, c = find_marker(L, t0 + (m1 - m0) * .99 - 3000, t0 + (m1 - m0) * 1.01 + 3000)
    if e is not None: drift = (e - t0) / (m1 - m0); how += "; end marker found, drift %.4f %%" % ((drift - 1) * 100)
    else: how += "; END MARKER NOT FOUND, drift not checked"
    ms = lambda s: t0 + (float(s) * 1000 - m0) * drift
    T = []
    for r in S:
        if r["label"] == "sync": continue
        b, f = ms(r["start_s"]), ms(r["end_s"]) + TAIL_MS; w = [l for l in L if b <= l[0] < f]; before = [l for l in L if l[0] < b]
        res = dict(trial=r["trial"], clip_id=r["clip_id"], label=r["label"], type=r["type"], lines=len(w), expected=int((f - b) / PERIOD_MS), max_p="", detect_ms="", event="", outcome="")
        if len(w) < MIN_COVER * res["expected"]: res["outcome"] = "NO DATA"
        else:
            res["max_p"] = max(l[1] for l in w); prev = before[-1][3] in CRYING if before else False; on = None
            carried = prev
            for l in w:
                c = l[3] in CRYING
                if c and not prev: on = l[0]; break
                prev = c
            if on is None and carried: res["outcome"] = "INVALID (still crying from the trial before)"
            else:
                res["detect_ms"] = "" if on is None else round(on - b); hit = on is not None
                res["outcome"] = {(1, 1): "TP", (1, 0): "FN", (0, 1): "FP", (0, 0): "TN"}[(int(r["label"] == "cry"), int(hit))]
        res["event"] = " ".join(i for t, i in ev if b <= t < f); T.append(res)
    n = {k: sum(t["outcome"] == k for t in T) for k in ("TP", "FN", "FP", "TN")}; miss = [t for t in T if t["outcome"] not in n]
    div = lambda x, y: x / y if y else None
    pr, rc = div(n["TP"], n["TP"] + n["FP"]), div(n["TP"], n["TP"] + n["FN"]); lat = sorted(t["detect_ms"] for t in T if t["outcome"] == "TP")
    R = dict(log=os.path.basename(a.log), alignment=how, trials_planned=len(T), trials_scored=len(T) - len(miss), trials_not_scored=len(miss), complete=not miss, **n, precision=pr, recall=rc,
             f1=div(2 * n["TP"], 2 * n["TP"] + n["FP"] + n["FN"]), accuracy=div(n["TP"] + n["TN"], len(T) - len(miss)), median_detect_ms=lat[len(lat) // 2] if lat else None, max_detect_ms=lat[-1] if lat else None,
             errors=[(t["trial"], t["clip_id"], t["type"], t["outcome"]) for t in T if t["outcome"] in ("FP", "FN")], not_scored=[(t["trial"], t["clip_id"], t["outcome"]) for t in miss])
    os.makedirs(a.out, exist_ok=True); json.dump(R, open(os.path.join(a.out, "playback_metrics.json"), "w"), indent=1)
    with open(os.path.join(a.out, "playback_trials.csv"), "w", newline="") as f: w = csv.DictWriter(f, T[0].keys()); w.writeheader(); w.writerows(T)
    print("alignment:", how); print("              said cry  said non-cry\ncry           %8d  %12d\nnon-cry       %8d  %12d" % (n["TP"], n["FN"], n["FP"], n["TN"]))
    for k in ("trials_planned", "trials_scored", "precision", "recall", "f1", "accuracy", "median_detect_ms", "max_detect_ms"): print(k, "=", R[k])
    for e in R["errors"]: print("error:", *e)
    if miss: print("INCOMPLETE: %d trials not scored:" % len(miss), R["not_scored"])
if __name__ == "__main__": main()
