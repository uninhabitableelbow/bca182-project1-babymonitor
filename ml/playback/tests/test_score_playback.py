"""Tests of the scorer on SYNTHETIC logs made here. They say nothing about the board or the classifier.
python test_score_playback.py"""
import csv, json, os, random, subprocess, sys, tempfile
H = os.path.dirname(os.path.abspath(__file__)); SC = os.path.join(H, "..", "score_playback.py")
MARK = [(1, 2.0), (0, 1.0), (1, 1.0), (0, 2.0), (1, 2.0)]

def schedule(p):
    t, rows = 19.5, [["MARK_START", "", "sync", "sync", 5, 13]]
    for k in range(10): rows.append([k + 1, "SYNTHETIC_%d" % k, "cry" if k % 2 == 0 else "non_cry", "synthetic", t, t + 7]); t += 13.5
    rows.append(["MARK_END", "", "sync", "sync", t, t + 8])
    with open(p, "w", newline="") as f: w = csv.writer(f); w.writerow("trial clip_id label type start_s end_s".split()); w.writerows(rows)
    return rows

def log(p, rows, detect, offset=123456, scale=1.0002, level=True, cut=None):
    rnd = random.Random(1); out = ["# SYNTHETIC LOG made by test_score_playback.py, not from a board"]; t = 0.2; state = "none"; end = float(rows[-1][5]) + 3
    while t < end:
        lv = -75 + rnd.random() * 2; p_ = .03; state = "none"
        for r in rows:
            a, b = float(r[4]), float(r[5])
            if r[2] == "sync":
                x = a
                for on, s in MARK:
                    if on and x + .25 <= t < x + s + .25: lv = -45 + rnd.random()
                    x += s
            else:
                if a + .25 <= t < b + .25: lv = -50 + rnd.random() * 3
                if r[0] in detect and a + 2.5 <= t < b + 2: p_, state = .93, "crying"
        ms = int(offset + t * 1000 * scale)
        if not (cut and cut[0] <= t < cut[1]):
            out.append("[%7d] CRYWIN n=%d p=%.3f state=%s%s" % (ms, len(out), p_, state, " level=%.1f" % lv if level else ""))   # as task_audio.c prints it
            if state == "crying" and len(out) > 1 and "crying" not in out[-2]: out.append("[%7d] CRYEVT id=3-%d t_ms=%d type=cry_start value=0.93" % (ms, ms, ms))
        if rnd.random() < .1: out.append("[%d] sens temp=29.1" % ms)
        t += .512
    open(p, "w").write("\n".join(out) + "\n")

def run(d, *extra):
    r = subprocess.run([sys.executable, SC, d + "/log.txt", d + "/s.csv", "--out", d, *extra], capture_output=True, text=True)
    return r, json.load(open(d + "/playback_metrics.json")) if r.returncode == 0 else None

def main():
    d = tempfile.mkdtemp(); rows = schedule(d + "/s.csv")
    log(d + "/log.txt", rows, {1, 3, 5, 7, 4}); r, m = run(d); assert m, r.stderr
    assert (m["TP"], m["FN"], m["FP"], m["TN"], m["complete"]) == (4, 1, 1, 4, True), m; assert "drift 0.0" in m["alignment"], m["alignment"]
    log(d + "/log.txt", rows, {1, 3, 5, 7, 9}, cut=(20, 40)); r, m = run(d)                       # lost log lines: never filled in
    assert not m["complete"] and m["trials_not_scored"] >= 1 and m["TP"] + m["FN"] + m["FP"] + m["TN"] == m["trials_scored"] < 10, m; assert "INCOMPLETE" in r.stdout
    log(d + "/log.txt", rows, {1}, level=False); r, m = run(d); assert r.returncode != 0 and "--start-ms" in r.stderr
    r, m = run(d, "--start-ms", str(123456 + 5000)); assert m["TP"] == 1 and m["FN"] == 4 and m["FP"] == 0, m
    open(d + "/log.txt", "w").write("hello\n"); r, m = run(d); assert r.returncode != 0
    print("scorer tests passed (synthetic logs only)")
main()
