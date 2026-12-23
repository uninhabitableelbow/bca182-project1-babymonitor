"""Decode every clip to 16 kHz mono int16, inspect it, find duplicates, split by source, write manifest.csv.

python prep.py [relabel] -> manifest.csv here, audio cache in <datasets>/cache/{audio.npy,clips.pkl}
"""
import collections, csv, glob, os, pickle, sys
import av, numpy as np, soundfile as sf, soxr
from joblib import Parallel, delayed
import sources as S

SR = 16000
REVIEW = {l.strip() for l in open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "reviewed_out.txt")) if l[0] != "#"}
CACHE = S.DS + "cache/"; os.makedirs(CACHE, exist_ok=True)
HERE = os.path.dirname(os.path.abspath(__file__))

def load(path):
    if path.endswith((".3gp", ".caf")):
        with av.open(path) as c:
            fr = [f.to_ndarray() for f in c.decode(audio=0)]; sr = c.streams.audio[0].codec_context.sample_rate
        x = np.concatenate([f.reshape(f.shape[0], -1)[0] for f in fr])
        x = x.astype(np.float32) / (32768.0 if np.issubdtype(x.dtype, np.integer) else 1.0)
    else:
        x, sr = sf.read(path, dtype="float32", always_2d=True); x = x.mean(1)
    x = x[: sr * 30]
    return (soxr.resample(x, sr, SR) if sr != SR else x), sr

def activity(x):
    """Per 32 ms frame: inside a run of at least 6 frames (0.19 s) that are tonal with a 220-1000 Hz pitch (normalised autocorrelation
    > 0.6 on 250-4000 Hz) and within 25 dB of the clip's loud level. Tuned by eye on 40 training spectrograms only."""
    n = len(x) // 512
    if n < 6: return np.zeros(max(n, 0), bool)
    pad = np.pad(np.asarray(x, np.float32), (256, 768)); w = np.hanning(1024)
    P = np.abs(np.fft.rfft(np.stack([pad[i * 512:i * 512 + 1024] for i in range(n)]) * w, 2048)) ** 2
    f = np.fft.rfftfreq(2048, 1 / SR); P[:, (f < 250) | (f > 4000)] = 0
    e = 10 * np.log10(P.sum(1) + 1e-9); ac = np.fft.irfft(P); wc = np.fft.irfft(np.abs(np.fft.rfft(w, 2048)) ** 2)[16:73]
    har = (ac[:, 16:73] / (ac[:, :1] + 1e-9) / (wc / (w ** 2).sum())).max(1); m = (e > np.percentile(e, 97) - 25) & (har > .6)
    o = np.zeros(n, bool); i = 0
    while i < n:
        j = i
        while j < n and m[j]: j += 1
        if j - i >= 6: o[i:j] = True
        i = max(j, i + 1)
    return o

def landmarks(x):
    """Shazam-style peak pairs, to find the same recording under two names."""
    n = len(x) // 256 - 1
    if n < 20: return np.zeros(0, np.int64), np.zeros(0, np.int32)
    fr = np.lib.stride_tricks.sliding_window_view(x, 512)[::256][:n] * np.hanning(512)
    M = np.log(np.abs(np.fft.rfft(fr))[:, 6:120] + 1e-4)
    from scipy.ndimage import maximum_filter
    t, f = np.nonzero((M == maximum_filter(M, (15, 15))) & (M > np.median(M) + 1.5))
    H, T = [], []
    for k in range(1, 6):
        dt, df = t[k:] - t[:-k], f[k:] - f[:-k]
        ok = (dt > 0) & (dt < 64)
        H.append((f[:-k][ok] * 128 + f[k:][ok]) * 64 + dt[ok]); T.append(t[:-k][ok])
    return np.concatenate(H).astype(np.int64), np.concatenate(T).astype(np.int32)

def work(c):
    try: x, sr = load(c["path"])
    except Exception as e: return dict(err=repr(e))
    if len(x) < 1600: return dict(err="shorter than 0.1 s")
    pk = float(np.abs(x).max()); rms = float(np.sqrt(np.mean(x ** 2)))
    y = np.round(x / max(pk, 1e-6) * 30000).astype(np.int16)
    return dict(err="", sr0=sr, sec=len(x) / SR, peak=pk, rms=rms, clip=float(np.mean(np.abs(x) > 0.98 * pk)) if pk > 0.9 else 0.0,
                audio=y, act=activity(y) if c["type"] == "cry" else np.zeros(len(y) // 512, bool), lm=landmarks(x))

def collect():
    out = []
    att = S.esc_attr()
    root = os.path.dirname(os.path.dirname(S.one("esc50/**/meta/esc50.csv")))
    for r in csv.DictReader(open(S.one("esc50/**/meta/esc50.csv"))):
        u, l = att.get(r["filename"].rsplit("-", 1)[0], ("unknown-" + r["src_file"], "not listed"))
        g = S.ESC_GROUP.get(r["category"], "household" if r["category"] in S.HOUSE else "environment")
        out.append(dict(id="esc_" + r["filename"][:-4], path=root + "/audio/" + r["filename"], source="ESC-50", licence="CC BY-NC 3.0 (set); clip " + l,
                        orig="freesound:" + r["src_file"], who="fs:" + u, type=g, detail=r["category"]))
    for i, w, g, u, l in S.fsd_select():
        out.append(dict(id="fsd_" + i, path=S.DS + "fsd50k/clips/" + i + ".wav", source="FSD50K", licence=l, orig="freesound:" + i, who="fs:" + u, type=g, detail=w))
    for p in sorted(glob.glob(S.DS + "donateacry/**/*.3gp", recursive=True) + glob.glob(S.DS + "donateacry/**/*.caf", recursive=True)):
        b = os.path.basename(p)
        out.append(dict(id="dac_" + b[:-4], path=p, source="donateacry-corpus", licence="ODbL 1.0 / DbCL 1.0", orig=b[:-4], who="dac:" + b[:36].lower(), type="cry", detail=b[-3:]))
    per = collections.Counter()
    for p in sorted(glob.glob(S.DS + "minilibri/**/*.flac", recursive=True), key=lambda p: S.h01(os.path.basename(p))):
        b = os.path.basename(p)[:-5]; sp = b.split("-")[0]; per[sp] += 1
        if per[sp] <= 16:
            out.append(dict(id="lib_" + b, path=p, source="Mini LibriSpeech dev-clean-2", licence="CC BY 4.0", orig=b, who="lib:" + sp, type="speech", detail="read speech"))
    return out

def assign(clips):
    """split by group. Verified cry groups, donateacry groups and the rest are drawn separately so each split gets some of each."""
    members = collections.defaultdict(list)
    for c in clips: members[c["group"]].append(c)
    split = {}
    def kind(g):
        s = {(c["source"] == "donateacry-corpus", c["type"] == "cry") for c in members[g]}
        return "ver" if (False, True) in s else "dac" if (True, True) in s else "lib" if members[g][0]["id"].startswith("lib") else "neg"
    for kd, tr, va in (("ver", .38, .20), ("dac", .62, .18), ("lib", .5, .15), ("neg", .60, .15)):
        gs = sorted((g for g in members if kind(g) == kd), key=S.h01)
        for i, g in enumerate(gs):
            q = (i + .5) / len(gs); split[g] = "train" if q < tr else "val" if q < tr + va else "test"
    return split

def main():
    clips = collect()
    res = Parallel(2, batch_size=16)(delayed(work)(c) for c in clips)
    for c, r in zip(clips, res): c.update(r)
    bad = [c for c in clips if c["err"]]
    # duplicates
    ok = [k for k, c in enumerate(clips) if not c["err"]]
    H = np.concatenate([clips[k]["lm"][0] for k in ok]); Tm = np.concatenate([clips[k]["lm"][1] for k in ok]).astype(np.int64)
    K = np.concatenate([np.full(len(clips[k]["lm"][0]), k, np.int64) for k in ok]); o = np.lexsort((K, H)); H, Tm, K = H[o], Tm[o], K[o]
    _, inv, cnt = np.unique(H, return_inverse=True, return_counts=True); rare = cnt[inv] <= 40; H, Tm, K = H[rare], Tm[rare], K[rare]; keys = []
    for j in range(1, 40):
        m = (H[j:] == H[:-j]) & (K[j:] != K[:-j]); keys.append((K[:-j][m] << 32) | (K[j:][m] << 16) | (Tm[j:][m] - Tm[:-j][m] + 8192))
    u, n = np.unique(np.concatenate(keys), return_counts=True); u, n = u[n >= 12], n[n >= 12]; best = {}
    for x, q in zip(u.tolist(), n.tolist()):
        a = (x >> 32, (x >> 16) & 65535); best[a] = max(best.get(a, 0), q)
    print("decoded and compared", len(ok), flush=True)
    dup = {}
    for (a, b), n in best.items():
        m = min(len(clips[a]["lm"][0]), len(clips[b]["lm"][0]))
        if n >= 12 and n >= 0.10 * m: dup[(a, b)] = n
    # groups = same uploader / app instance / speaker / original, or same recording
    par = {}
    def find(x):
        par.setdefault(x, x)
        while par[x] != x: par[x] = par[par[x]]; x = par[x]
        return x
    for c in clips: par[find(c["orig"])] = find(c["who"])
    cross = []
    for (a, b), n in dup.items():
        if find(clips[a]["who"]) != find(clips[b]["who"]): cross.append((clips[a]["id"], clips[b]["id"], n))
        par[find(clips[a]["who"])] = find(clips[b]["who"])
    drop = set()
    for (a, b) in sorted(dup):   # keep the first copy of a full duplicate
        if a not in drop and dup[(a, b)] >= 0.5 * min(len(clips[a]["lm"][0]), len(clips[b]["lm"][0])): drop.add(b)
    for c in clips: c["group"] = find(c["who"])
    split = assign(clips)
    out, pos = [], 0
    kept = []
    for k, c in enumerate(clips):
        c["split"] = c["split0"] = split[c["group"]]; c["note"] = ""
        if c["err"]: c["split"], c["note"] = "excluded", c["err"]
        elif k in drop: c["split"], c["note"] = "excluded", "duplicate"
        elif c["rms"] < 3e-5: c["split"], c["note"] = "excluded", "silent"
        elif c["type"] == "cry" and c["act"].sum() * .032 < (1.5 if c["source"] == "donateacry-corpus" else .4):
            c["split"], c["note"] = "excluded", "no clear cry found (activity rule)"
        elif c["id"] in REVIEW: c["split"], c["note"] = "excluded", "not a cry on the spectrogram"
        if not c["err"]:
            c["off"], c["len"] = pos, len(c["audio"]); pos += len(c["audio"]); kept.append(c.pop("audio"))
        c.pop("lm", None)
    np.save(CACHE + "audio.npy", np.concatenate(kept)); pickle.dump(clips, open(CACHE + "clips.pkl", "wb"))
    print("unreadable", [(c["id"], c["err"]) for c in bad][:10], len(bad))
    print("duplicate pairs", len(dup), "dropped", len(drop), "linking different sources", len(cross)); print(cross[:40])
    write(clips)

def relabel():
    """recompute the activity rule from the cached audio (same result as a full run)"""
    clips = pickle.load(open(CACHE + "clips.pkl", "rb")); A = np.load(CACHE + "audio.npy", mmap_mode="r"); sp = assign(clips)
    for c in clips:
        if c["err"] or c["note"] in ("duplicate", "silent"): continue
        if c["type"] == "cry":
            c["act"] = activity(A[c["off"]:c["off"] + c["len"]])
            if c["act"].sum() * .032 < (1.5 if c["source"] == "donateacry-corpus" else .4): c["split"], c["note"] = "excluded", "no clear cry found (activity rule)"
            elif c["id"] in REVIEW: c["split"], c["note"] = "excluded", "not a cry on the spectrogram"
            else: c["split"], c["note"] = sp[c["group"]], ""
    pickle.dump(clips, open(CACHE + "clips.pkl", "wb")); write(clips)

def write(clips):
    root = S.DS
    with open(HERE + "/manifest.csv", "w", newline="", encoding="utf8") as f:
        w = csv.writer(f); w.writerow("id file source licence original_id source_group label type detail split seconds sample_rate_original rms_dbfs clipped_fraction cry_activity_s note".split())
        for c in clips:
            v = [""] * 5 if c["err"] else ["%.2f" % c["sec"], c["sr0"], "%.1f" % (20 * np.log10(c["rms"] + 1e-9)), "%.4f" % c["clip"], "%.2f" % (c["act"].sum() * .032) if c["type"] == "cry" else ""]
            w.writerow([c["id"], c["path"].replace("\\", "/").replace(root, ""), c["source"], c["licence"], c["orig"], c["group"], "cry" if c["type"] == "cry" else "non_cry", c["type"], c["detail"], c["split"]] + v + [c["note"]])
    t = collections.Counter((c["type"], c["split"]) for c in clips)
    for g in sorted({c["type"] for c in clips}): print("%-14s" % g, {s: t[(g, s)] for s in ("train", "val", "test", "excluded")})
    print(collections.Counter((c["source"], c["note"]) for c in clips if c["split"] == "excluded"))
    for s in ("train", "val", "test"):
        cc = [c for c in clips if c["split"] == s]
        print(s, "groups cry verified", len({c["group"] for c in cc if c["type"] == "cry" and c["source"] != "donateacry-corpus"}), "dac", len({c["group"] for c in cc if c["source"] == "donateacry-corpus"}),
              "non-cry", len({c["group"] for c in cc if c["type"] != "cry"}), "non-cry h %.2f" % (sum(c["sec"] for c in cc if c["type"] != "cry") / 3600), "cry h %.2f" % (sum(c["sec"] for c in cc if c["type"] == "cry") / 3600))
relabel() if sys.argv[1:] == ["relabel"] else main()
