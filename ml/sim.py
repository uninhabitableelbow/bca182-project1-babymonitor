"""Synthetic board conditions, shaped by the noise spectrum measured on the real board (the recordings were deleted).
Everything made here is SYNTHETIC augmentation or simulation, not a board recording."""
import hashlib
from common import *

_cache = {}
def colored_noise(n, rng):
    """random noise + mains hum with the band levels of mic-spectrum-20261223.csv; float, full scale 1"""
    want, n = n, -(-n // 65536) * 65536        # a few fixed FFT sizes keep this fast
    if n not in _cache:
        f = np.fft.rfftfreq(n, 1 / SR); d = noise_density(f); d[f < 20] = 0; d[(f >= 100) & (f < 150)] *= .1; _cache[n] = np.sqrt(d * SR * n / 2 / 2)
    a = _cache[n]; x = np.fft.irfft((rng.normal(size=len(a)) + 1j * rng.normal(size=len(a))) * a, n)
    t = np.arange(n) / SR; h = 50 if rng.random() < .3 else 60                       # 60 Hz mains in the Philippines; 50 Hz for variety
    for k, l in ((1, -68), (2, -60.7), (3, -72), (4, -76), (5, -76), (6, -80), (7, -84), (9, -88)):
        x = x + 10 ** ((l + rng.normal(0, 3)) / 20) * np.sqrt(2) * np.sin(2 * np.pi * h * k * t + rng.uniform(0, 7))
    return x[:want].astype(np.float32)

_bank = None
def noise_slice(n, rng):
    """random piece (up to 40 s) of a fixed bank of 24 synthetic noises, seed 20261223"""
    global _bank
    if _bank is None:
        p = CACHE + "noise_bank.npy"
        if not os.path.exists(p):
            r = np.random.default_rng(20261223); np.save(p, np.stack([colored_noise(40 * SR, r) for _ in range(24)]))
        _bank = np.load(p)
    o = int(rng.integers(0, 40 * SR - n + 1)); return _bank[rng.integers(24), o:o + n]

def stream_audio(c, A, sim=True):
    """1.0 s lead + clip + 2.0 s tail as int16. sim: level drawn from 200-1500 LSB rms (over the loud half second), small-speaker
    high-pass and synthetic room noise; else the clean clip at -26 dBFS rms with digital silence around it."""
    rng = np.random.default_rng(int(hashlib.sha256(("stream" + c["id"]).encode()).hexdigest()[:8], 16))
    x = np.array(A[c["off"]:c["off"] + c["len"]], np.float32)
    k = min(len(x), 8000); p = np.convolve(x[: len(x) // 80 * 80].reshape(-1, 80).__pow__(2).mean(1), np.ones(max(1, k // 80)) / max(1, k // 80), "valid"); r = np.sqrt(p.max()) + 1e-6
    if sim:
        m = -(-len(x) // 65536) * 65536; f = np.fft.rfftfreq(m, 1 / SR); x = np.fft.irfft(np.fft.rfft(x, m) / np.sqrt(1 + (rng.uniform(200, 450) / np.maximum(f, 1)) ** 4), m)[:len(x)]
        lev = np.exp(rng.uniform(np.log(200), np.log(1500))) / 32768
    else: lev = 10 ** (-26 / 20)
    if c.get("digital_silence"): lev = 0
    y = np.zeros(SR + len(x) + 2 * SR, np.float32); y[SR:SR + len(x)] = x / r * lev
    if sim: y += noise_slice(len(y), rng) * 10 ** (rng.uniform(-3, 5) / 20)
    return np.round(np.clip(y, -1, .99996) * 32767).astype(np.int16)

def board_stream(c, A, sim=True):
    s = stream_audio(c, A, sim); L = logmel(s.astype(np.float32) / 32768); k = len(L) // STRIDE
    cry = c["type"] == "cry"; act = np.zeros(len(L) + FRAMES); o = SR // N + 1; a = c["act"] if cry else np.zeros(0); act[o:o + len(a)] = a[: len(act) - o]
    n = np.array([act[max(0, (j + 1) * STRIDE - FRAMES):(j + 1) * STRIDE].sum() for j in range(k)])
    return dict(id=c["id"], L=L, cry=cry, type=c["type"], src=c["source"], group=c["group"], sec=c["sec"], lab=np.where(n >= 12, 1, np.where(n > 2, -1, -1 if cry and n.any() else 0)) if cry else np.zeros(k, int))
