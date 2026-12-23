"""Feature definition, model definition and paths shared by training, export and tests."""
import os, numpy as np, torch, torch.nn as nn
torch.set_num_threads(2)
HERE = os.path.dirname(os.path.abspath(__file__))
DS = os.environ.get("CRY_DATASETS", "C:/Users/Administrator/bca182-tools/datasets").rstrip("/") + "/"
CACHE = DS + "cache/"
SR, N, FRAMES, BANDS, STRIDE = 16000, 512, 64, 32, 16      # 32 ms frames, 2.048 s window, one result per 0.512 s
F_LO, F_HI = 290.0, 3600.0

# Room noise measured on the real board (docs/evidence/mic-spectrum-20261223.csv): band edges in Hz, dBFS in the band
NOISE = [(20, 60, -69.7), (60, 100, -62.0), (100, 150, -60.5), (150, 250, -71.4), (250, 400, -68.6), (400, 630, -75.4), (630, 1000, -74.3),
         (1000, 1600, -73.6), (1600, 2500, -76.6), (2500, 4000, -76.0), (4000, 6300, -83.1), (6300, 7900, -88.1)]
def noise_density(f):
    """mean-square per Hz (full scale = 1) at frequency f, log-interpolated between band centres"""
    c = np.log([np.sqrt(a * b) for a, b, _ in NOISE]); d = [l - 10 * np.log10(b - a) for a, b, l in NOISE]
    return 10 ** (np.interp(np.log(np.maximum(f, 1.0)), c, d) / 10)

HANN = np.hanning(N + 1)[:N].astype(np.float32)
SCALE = 2.0 / (N * float((HANN ** 2).sum()))             # bin power -> mean square
def filterbank():
    mel = lambda f: 2595 * np.log10(1 + f / 700); inv = lambda m: 700 * (10 ** (m / 2595) - 1)
    e = inv(np.linspace(mel(F_LO), mel(F_HI), BANDS + 2)); f = np.arange(N // 2 + 1) * SR / N
    W = np.zeros((BANDS, N // 2 + 1), np.float32)
    for b in range(BANDS):
        lo, c, hi = min(e[b], e[b + 1] - 32), e[b + 1], max(e[b + 2], e[b + 1] + 32)
        w = np.maximum(0, np.minimum((f - lo) / (c - lo), (hi - f) / (hi - c))); W[b] = w / w.sum()
    return W
FB = filterbank()
EPS = (FB @ (noise_density(np.arange(N // 2 + 1) * SR / N) * SR / N)).astype(np.float32)  # expected room noise per band
_c = (FB * np.arange(N // 2 + 1)).sum(1); LEVEL_W = np.gradient(_c).astype(np.float32)   # bins represented by each band, for the level
_H, _F, _E = torch.from_numpy(HANN), torch.from_numpy(FB.T.copy()), torch.from_numpy(EPS)

def logmel(x):
    """x: (..., samples) float, full scale 1 -> (..., frames, 32) natural log of band power with the board noise as floor"""
    x = torch.as_tensor(x, dtype=torch.float32); n = x.shape[-1] // N
    fr = x[..., : n * N].reshape(*x.shape[:-1], n, N) * _H
    X = torch.fft.rfft(fr); return torch.log((X.real ** 2 + X.imag ** 2) * SCALE @ _F + _E)
def norm(L):  # (..., 64, 32)
    return (L - L.mean((-1, -2), keepdim=True)) * 0.5
LOG_EPS = torch.log(_E)

def windows(L):
    """(frames,32) -> (k,64,32); like the C code: history starts as 'silence', a result every 16 frames"""
    P = torch.cat([LOG_EPS.expand(FRAMES - STRIDE, BANDS), L]); return P.unfold(0, FRAMES, STRIDE).transpose(1, 2)

class Net(nn.Module):
    """small depthwise-separable CNN; input (B,64,32)"""
    def __init__(s, c=(12, 24, 32)):
        super().__init__(); a, b, d = c; s.c = c
        cb = lambda i, o, k, st, p, g=1: nn.Sequential(nn.Conv2d(i, o, k, st, p, groups=g, bias=False), nn.BatchNorm2d(o), nn.ReLU())
        s.c1 = cb(1, a, 5, (4, 2), 2); s.d1 = cb(a, a, 3, 2, 1, a); s.p1 = cb(a, b, 1, 1, 0)
        s.d2 = cb(b, b, 3, 2, 1, b); s.p2 = cb(b, d, 1, 1, 0); s.d3 = cb(d, d, 3, 1, 1, d); s.p3 = cb(d, d, 1, 1, 0)
        s.drop = nn.Dropout(0.2); s.fc = nn.Linear(2 * d, 1)
    def forward(s, x):
        y = s.p3(s.d3(s.p2(s.d2(s.p1(s.d1(s.c1(x.unsqueeze(1))))))))
        return s.fc(s.drop(torch.cat([y.mean((2, 3)), y.amax((2, 3))], 1)))[:, 0]
class Mlp(nn.Module):
    def __init__(s, h=32):
        super().__init__(); s.net = nn.Sequential(nn.BatchNorm1d(96), nn.Linear(96, h), nn.ReLU(), nn.Dropout(.2), nn.Linear(h, 1)) if h else nn.Sequential(nn.BatchNorm1d(96), nn.Linear(96, 1))
    def forward(s, x): return s.net(stats(x))[:, 0]
def stats(x):  # per band: mean, standard deviation, mean absolute change between frames
    return torch.cat([x.mean(1), x.std(1), (x[:, 1:] - x[:, :-1]).abs().mean(1)], 1)

class Confirm:
    """crying = at least K of the last M windows >= thr; ends after OFF windows in a row below thr"""
    def __init__(s, thr=.5, K=3, M=4, OFF=4): s.thr, s.K, s.M, s.OFF, s.h, s.on, s.low = thr, K, M, OFF, 0, 0, 0
    def update(s, p):
        hit = p >= s.thr; s.h = ((s.h << 1) | hit) & ((1 << s.M) - 1); s.low = 0 if hit else s.low + 1
        if s.on:
            if s.low >= s.OFF: s.on = 0; s.h = 0
        elif bin(s.h).count("1") >= s.K: s.on = 1
        return 2 if s.on else 1 if hit else 0

def rule_score(W, prom, lo, hi):
    """baseline without learning: share of frames that are loud, tonal (strongest band stands out by `prom` dB) and peak inside bands lo..hi"""
    d = (W - LOG_EPS) * 4.343; pk, ix = W.max(-1); med = W.median(-1).values
    return ((d.amax(-1) > 12) & ((pk - med) * 4.343 > prom) & (ix >= lo) & (ix <= hi)).float().mean(-1).numpy()
