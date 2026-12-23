"""Train and select on train/validation only. The test split is never loaded here.

python train.py pool            build the augmented training windows (synthetic augmentation of real clips)
python train.py fit NAME [c]    train one model: s, m, l (CNN sizes), mlp, lr
python train.py select          validation table for all trained models + confirmation rule -> results/validation.json
"""
import json, pickle, sys, time
from common import *
from sim import board_stream, noise_slice

RNG = np.random.default_rng(182)
W = FRAMES * N
clips = [c for c in pickle.load(open(CACHE + "clips.pkl", "rb")) if c["split"] in ("train", "val")]
A = np.load(CACHE + "audio.npy", mmap_mode="r")
RUN = DS + "runs/"; os.makedirs(RUN, exist_ok=True)

def sampler(cs, rng):
    """type first (weighted), then source group, then clip, so that a prolific uploader does not dominate"""
    by = {}
    for c in cs: by.setdefault(c["type"], {}).setdefault(c["group"], []).append(c)
    wt = dict(household=1.6, environment=1.0, speech=1.5, music=1.6, child_speech=1.8, laughter=1.4, singing=1.6, scream_shout=1.5, cat=1.5, alarm_phone=1.4, bird=1.0, animal=.8, dog=.8, adult_cry=1.2)
    ty = list(by); p = np.array([wt.get(t, 1.) for t in ty]); p /= p.sum(); gr = {t: list(by[t]) for t in ty}
    return lambda: (lambda t: (lambda g: g[rng.integers(len(g))])(by[t][gr[t][rng.integers(len(gr[t]))]]))(ty[rng.choice(len(ty), p=p)])

def segment(c, rng, need_cry):
    """2.05 s of the clip (random speed 0.9-1.12, random place), unit RMS over the loud part; None if a cry clip has too little crying there"""
    sp = rng.uniform(.9, 1.12); L = int(W * sp) + 2
    for _ in range(8):
        if c["len"] >= L: o, a = int(rng.integers(0, c["len"] - L + 1)), 0
        else:
            o = 0; a = int(rng.integers(0, L - c["len"] + 1))
            if c["len"] < L and not need_cry: a = int(rng.integers(-c["len"] // 2, L - c["len"] // 2))   # may be cut at the window edge
        if not need_cry or c["act"][o // N:(o + min(L, c["len"])) // N].sum() >= 12: break
    else: return None
    buf = np.zeros(L, np.float32); s0, d0 = o + max(0, -a), max(0, a); n = min(L - d0, c["len"] - s0)
    if n <= 0: return None
    buf[d0:d0 + n] = A[c["off"] + s0:c["off"] + s0 + n]
    x = np.interp(np.arange(W) * sp, np.arange(L), buf).astype(np.float32)
    r = np.sqrt((x ** 2).mean() * W / max(N, min(W, n))) + 1e-3
    return x / r

F = np.fft.rfftfreq(2 * W, 1 / SR)
_chan = None
def channel(X, rng):
    """random room, loudspeaker, microphone and codec response, drawn from 400 synthetic ones (frequency domain)"""
    global _chan
    if _chan is None:
        _chan = torch.zeros(400, len(F), dtype=torch.complex64); lf = np.log2(np.maximum(F, 20) / 1000)
        for i in range(400):
            g = np.interp(lf, np.linspace(-3.5, 3, 9), rng.normal(0, 4, 9)) + rng.uniform(-3, 3) * lf          # +-dB ripples and tilt
            if rng.random() < .5: g -= 10 * np.log10(1 + (rng.uniform(150, 600) / np.maximum(F, 1)) ** 4)        # small speaker: no bass
            if rng.random() < .5: g -= 10 * np.log10(1 + (F / rng.uniform(2800, 7000)) ** 16)                   # band-limited recording/codec
            h = np.zeros(2 * W, np.float32); h[0] = 1
            if rng.random() < .6:                                                                              # room reverb
                t60 = rng.uniform(.1, .7); n = int(t60 * SR); q = rng.normal(0, 1, n) * np.exp(-6.9 * np.arange(n) / n); h[:n] += q * rng.uniform(.2, 1.2) / np.sqrt((q ** 2).sum())
            _chan[i] = torch.from_numpy((np.fft.rfft(h) * 10 ** (g / 20)).astype(np.complex64))
    ix = torch.from_numpy(rng.integers(0, 400, len(X))); Y = torch.fft.rfft(torch.from_numpy(X), 2 * W)
    return torch.fft.irfft(Y * _chan[ix], 2 * W)[:, :W].numpy()

def make(n, rng, cs):
    ver = [c for c in cs if c["type"] == "cry" and c["source"] != "donateacry-corpus"]; dac = [c for c in cs if c["source"] == "donateacry-corpus"]
    sv, sd, sn = sampler(ver, rng), sampler(dac, rng), sampler([c for c in cs if c["type"] != "cry"], rng)
    B, X, y, ty = 64, [], [], []
    while len(X) * B < n:
        S, M, lab, t = [], [], [], []
        while len(S) < B:
            q = rng.random()
            if q < .42: c = sv() if rng.random() < .5 else sd(); s = segment(c, rng, True); l = 1
            elif q < .93: c = sn(); s = segment(c, rng, False); l = 0
            else: c = dict(type="noise_only"); s = np.zeros(W, np.float32); l = 0
            if s is None: continue
            m = np.zeros(W, np.float32)
            if c["type"] != "noise_only" and rng.random() < .35:
                m = segment(sn(), rng, False); m = 0 * s if m is None else m * 10 ** (-rng.uniform(3 if l else -3, 25) / 20)
            S.append(s); M.append(m); lab.append(l); t.append(c["type"])
        Z = channel(np.stack(S), rng); mix = np.array([m.any() for m in M])
        if mix.any(): Z[mix] += channel(np.stack(M)[mix], rng)
        r = np.sqrt((Z ** 2).mean(1, keepdims=True)) + 1e-9
        lev = np.exp(rng.uniform(np.log(80), np.log(3500), (B, 1)))                                        # LSB rms at the microphone
        Z = np.where(r > 1e-6, Z / r * lev, 0) / 32768
        nz = np.stack([noise_slice(W, rng) for _ in range(B)]) * 10 ** (rng.uniform(-8, 8, (B, 1)) / 20)    # synthetic, shaped like the measured room noise
        Z = np.clip(Z + nz, -1, 1); Z = np.round(Z * 32767) / 32768
        if len(X) % 100 == 0: print("pool", len(X) * B, time.strftime("%H:%M:%S"), flush=True)
        X.append(logmel(Z).numpy().astype(np.float16)); y += lab; ty += t
    return np.concatenate(X), np.array(y, np.float32), np.array(ty)

def val_streams():
    """each validation clip as the board would hear it: (features, is cry, activity, type, seconds)"""
    out = []
    for c in clips:
        if c["split"] == "val": out.append(board_stream(c, A))
    return out

def build(name): return dict(s=lambda: Net((8, 16, 24)), m=lambda: Net((12, 24, 32)), l=lambda: Net((12, 24, 48)), mlp=lambda: Mlp(32), lr=lambda: Mlp(0))[name]()
def predict(m, L):
    m.eval()
    with torch.no_grad(): return torch.sigmoid(m(norm(windows(L)))).numpy()

def fit(name, seed=0, epochs=None):
    torch.manual_seed(seed); z = np.load(RUN + "pool.npz"); X = torch.from_numpy(z["X"]); y = torch.from_numpy(z["y"])
    V = pickle.load(open(RUN + "val.pkl", "rb")); m = build(name); E = epochs or 14
    opt = torch.optim.AdamW(m.parameters(), 3e-3, weight_decay=2e-3); steps = E * (len(X) // 256); sch = torch.optim.lr_scheduler.OneCycleLR(opt, 6e-3, steps)
    for ep in range(E):
        m.train(); t0 = time.time(); tot = 0
        for ix in torch.randperm(len(X))[: len(X) // 256 * 256].view(-1, 256):
            x = X[ix].float()
            if name not in ("lr", "mlp"):
                for _ in range(1):   # SpecAugment-like masks
                    f = int(torch.randint(0, 28, (1,))); x[: 128, :, f:f + 4] = x[: 128].mean((1, 2), keepdim=True)
            loss = nn.functional.binary_cross_entropy_with_logits(m(norm(x)), y[ix] * .96 + .02); opt.zero_grad(); loss.backward(); opt.step(); sch.step(); tot += loss.item()
        if ep % 3 == 2 or ep == E - 1:
            print(name, seed, ep, "loss %.4f" % (tot / (len(X) // 256)), "val AUC window %.4f" % win_auc(m, V), "%.0fs" % (time.time() - t0), flush=True)
    torch.save(m.state_dict(), RUN + "%s_%d.pt" % (name, seed))

def win_labels(v): return v["lab"]     # 1 cry, 0 not, -1 unclear (cry clip, but little crying in this window)
def win_auc(m, V):
    from sklearn.metrics import roc_auc_score
    p = np.concatenate([predict(m, v["L"]) for v in V]); l = np.concatenate([win_labels(v) for v in V]); k = l >= 0
    return roc_auc_score(l[k], p[k])

def clip_eval(P, V, thr, K, M, OFF=4):
    """clip level after the confirmation rule; false events are counted as separate 'crying' starts"""
    det, fe = [], []
    for p, v in zip(P, V):
        c = Confirm(thr, K, M, OFF); st = [c.update(q) for q in p]
        n = sum(1 for a, b in zip([0] + st, st) if b == 2 and a != 2); det.append(n > 0); fe.append(n)
    return np.array(det), np.array(fe)

def select():
    V = pickle.load(open(RUN + "val.pkl", "rb")); cry = np.array([v["cry"] for v in V]); ver = np.array([v["src"] != "donateacry-corpus" for v in V])
    hrs = sum(v["sec"] for v in V if not v["cry"]) / 3600; rows = []
    for f in sorted(os.listdir(RUN)):
        if not f.endswith(".pt") or f.startswith("final"): continue
        m = build(f.split("_")[0]); m.load_state_dict(torch.load(RUN + f, weights_only=True)); P = [predict(m, v["L"]) for v in V]; auc = win_auc(m, V)
        for K, M in ((2, 2), (2, 3), (3, 3), (3, 4), (4, 5), (4, 6), (3, 5)):
            for thr in np.arange(.3, .96, .05):
                d, fe = clip_eval(P, V, thr, K, M); tp = (d & cry).sum(); fp = (d & ~cry).sum()
                rows.append(dict(model=f[:-3], auc=round(float(auc), 4), K=K, M=M, thr=round(float(thr), 2), recall=float(tp / cry.sum()), recall_verified=float((d & cry & ver).sum() / (cry & ver).sum()),
                                 precision=float(tp / max(1, tp + fp)), f1=float(2 * tp / (2 * tp + fp + (cry & ~d).sum())), fp_clips=int(fp), n_noncry=int((~cry).sum()), fp_events_per_h=float(fe[~cry].sum() / hrs)))
    json.dump(rows, open(HERE + "/results/validation.json", "w"), indent=0)
    print("val cry clips", cry.sum(), "verified", (cry & ver).sum(), "non-cry", (~cry).sum(), "hours %.2f" % hrs)
    for mod in sorted({r["model"] for r in rows}):
        rr = sorted((r for r in rows if r["model"] == mod), key=lambda r: -r["f1"])[:3]
        for r in rr: print({k: (round(v, 3) if isinstance(v, float) else v) for k, v in r.items()})

if __name__ == "__main__":
    a = sys.argv[1]
    if a == "pool":
        n = int(sys.argv[2]) if len(sys.argv) > 2 else 60000
        if not os.path.exists(RUN + "val.pkl"): pickle.dump(val_streams(), open(RUN + "val.pkl", "wb"))
        t0 = time.time()
        X, y, ty = make(n, RNG, [c for c in clips if c["split"] == "train"]); np.savez(RUN + "pool.npz", X=X, y=y, ty=ty); print(X.shape, y.mean(), "%.0fs" % (time.time() - t0), flush=True)
    elif a == "fit": fit(sys.argv[2], *(int(v) for v in sys.argv[3:]))
    else: select()
