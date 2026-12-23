"""Build the board playback test from the locked test split.

python make_playlist.py [out_dir]     default out_dir = <datasets>/playback (outside the repo: licences, size)
Writes cry_playback.wav + .mp3 there and schedule.csv (no audio) next to this script.
Layout: 5 s silence, sync marker, clips in a fixed random order with gaps, end marker.
Sync marker: tone sweep 600-3000 Hz, on-off pattern 2 s on, 1 s off, 1 s on, 2 s off, 2 s on (levels show it in the board log).
"""
import csv, os, pickle, sys
import numpy as np
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
from common import CACHE, DS, HERE, SR

SEED, GAP, MAXS, MINS = 20261223, 6.5, 8.0, 4.0
NCRY = 30
NON = dict(speech=6, child_speech=3, music=5, singing=2, household=5, laughter=2, scream_shout=2, cat=1, alarm_phone=1, silence=3)
MARK = [(1, 2.0), (0, 1.0), (1, 1.0), (0, 2.0), (1, 2.0)]

def marker():
    out = []
    for on, s in MARK:
        t = np.arange(int(s * SR)) / SR; f0, f1 = 600.0, 3000.0
        out.append(on * .35 * np.sin(2 * np.pi * (f0 * t + (f1 - f0) * t ** 2 / 2 / s)))
    return np.concatenate(out)

def excerpt(c, A):
    """up to 8 s; for a cry the part with the most crying (activity rule in data/prep.py), otherwise the loudest part"""
    x = np.asarray(A[c["off"]:c["off"] + c["len"]], np.float32) / 32768; n = int(MAXS * SR); st = 0
    if len(x) > n:
        k = len(x) // 512; e = c["act"][:k].astype(float) if c["type"] == "cry" else (x[: k * 512].reshape(k, 512) ** 2).mean(1)
        s = np.convolve(e, np.ones(n // 512), "valid"); st = int(s.argmax()) * 512
    y = x[st:st + n].copy(); w = 4000; r = np.sqrt(np.convolve(y ** 2, np.ones(w) / w, "valid")[::200].max()) + 1e-6
    y *= min(.16 / r, .95 / np.abs(y).max()); f = 160; y[:f] *= np.linspace(0, 1, f); y[-f:] *= np.linspace(1, 0, f)
    return y, st / SR

def choose(clips, rng):
    T = [c for c in clips if c["split"] == "test" and c["sec"] >= MINS]
    T = [T[i] for i in rng.permutation(len(T))]; pick = []
    def take(cand, n, per_group):
        g = {}; k = 0
        for c in cand:
            if k >= n: break
            if g.get(c["group"], 0) >= per_group or any(p["orig"] == c["orig"] for p in pick): continue
            g[c["group"]] = g.get(c["group"], 0) + 1; pick.append(c); k += 1
        return k
    cry = [c for c in T if c["type"] == "cry" and c["act"].sum() * .032 >= 2.5]
    n = take([c for c in cry if c["source"] != "donateacry-corpus"], NCRY, 2)     # human-checked labels first
    n += take([c for c in cry if c["source"] == "donateacry-corpus"], NCRY - n, 1)
    assert n >= 25, n
    for t, k in NON.items():
        if t == "silence": continue
        if t == "speech":  # half read speech, half everyday speech
            m = take([c for c in T if c["type"] == t and c["id"][:3] == "lib"], k // 2, 1); m += take([c for c in T if c["type"] == t and c["id"][:3] != "lib"], k - k // 2, 1)
        else: m = take([c for c in T if c["type"] == t], k, 1)
        if m < k: print("only", m, "of", k, t)
    return pick

def main():
    out = sys.argv[1] if len(sys.argv) > 1 else DS + "playback"; os.makedirs(out, exist_ok=True)
    clips = pickle.load(open(CACHE + "clips.pkl", "rb")); A = np.load(CACHE + "audio.npy", mmap_mode="r"); rng = np.random.default_rng(SEED)
    pick = choose(clips, rng); items = [(c,) + excerpt(c, A) for c in pick]
    for k in range(NON["silence"]):
        items.append((dict(id="silence_%d" % (k + 1), type="silence", source="made here: digital silence", licence="none", orig="-"), np.zeros(int(6 * SR)), 0.0))
    items = [items[i] for i in rng.permutation(len(items))]
    au, rows, t = [np.zeros(5 * SR), marker(), np.zeros(int(GAP * SR))], [], 0
    pos = sum(map(len, au)); rows.append(["MARK_START", "", "sync", "sync", "5.000", "%.3f" % (5 + sum(s for _, s in MARK)), "", "", "", ""])
    for k, (c, y, st) in enumerate(items):
        rows.append([k + 1, c["id"], "cry" if c["type"] == "cry" else "non_cry", c["type"], "%.3f" % (pos / SR), "%.3f" % ((pos + len(y)) / SR), "%.2f" % st, c["source"], c["licence"], c["orig"]])
        au += [y, np.zeros(int(GAP * SR))]; pos += len(y) + int(GAP * SR)
    m = marker(); rows.append(["MARK_END", "", "sync", "sync", "%.3f" % (pos / SR), "%.3f" % ((pos + len(m)) / SR), "", "", "", ""]); au += [m, np.zeros(3 * SR)]
    x = np.concatenate(au); pcm = np.round(np.clip(x, -1, 1) * 32767).astype(np.int16)
    import soundfile as sf, av
    sf.write(out + "/cry_playback.wav", pcm, SR, subtype="PCM_16")
    with av.open(out + "/cry_playback.mp3", "w") as f:
        s = f.add_stream("libmp3lame", rate=44100); s.bit_rate = 160000; s.layout = "mono"
        rs = av.AudioResampler(format="s16p", layout="mono", rate=44100)
        for i in range(0, len(pcm), 16000):
            fr = av.AudioFrame.from_ndarray(pcm[None, i:i + 16000], format="s16", layout="mono"); fr.sample_rate = SR; fr.pts = i
            for r in rs.resample(fr):
                for p in s.encode(r): f.mux(p)
        for r in rs.resample(None):
            for p in s.encode(r): f.mux(p)
        for p in s.encode(None): f.mux(p)
    with open(HERE + "/playback/schedule.csv", "w", newline="", encoding="utf8") as f:
        w = csv.writer(f); w.writerow("trial clip_id label type start_s end_s excerpt_from_s source licence original_id".split()); w.writerows(rows)
    n = sum(r[2] == "cry" for r in rows); print("%d cry, %d non-cry, %.1f min ->" % (n, len(items) - n, len(x) / SR / 60), out)
if __name__ == "__main__": main()
