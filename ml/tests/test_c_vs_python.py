"""Compile the exported C on this PC and compare it with the Python model on real clips (train/validation clips only).
python test_c_vs_python.py model.pt [clips]      PC-only test"""
import glob, os, pickle, subprocess, sys, tempfile
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
from common import *
from sim import stream_audio
import warnings

T = os.path.expanduser("~/.platformio/packages/")
def main():
    ck = torch.load(sys.argv[1], weights_only=True); n = int(sys.argv[2]) if len(sys.argv) > 2 else 150
    m = Net(tuple(ck["c"])); m.load_state_dict(ck["state"]); m.eval(); d = tempfile.mkdtemp(); E = HERE + "/export/"
    env = dict(os.environ, PATH=T.replace("/", os.sep) + "toolchain-gccmingw32" + os.sep + "bin;" + os.environ["PATH"])
    subprocess.run([T + "toolchain-gccmingw32/bin/gcc.exe", "-std=c99", "-O2", "-Wall", "-Wextra", "-Wpedantic", "-Werror", "-msse2", "-mfpmath=sse", HERE + "/tests/cry_cli.c", E + "cry_detect.c", "-o", d + "/cry_cli.exe", "-lm"], check=True, env=env)
    clips = [c for c in pickle.load(open(CACHE + "clips.pkl", "rb")) if c["split"] in ("train", "val")]; A = np.load(CACHE + "audio.npy", mmap_mode="r")
    rng = np.random.default_rng(5); sel = [clips[i] for i in rng.choice(len(clips), n, replace=False)]; sig = [stream_audio(c, A, i % 4 != 0) for i, c in enumerate(sel)]
    sig += [np.zeros(48000, np.int16), np.full(48000, 32767, np.int16), rng.integers(-32768, 32768, 48000).astype(np.int16)]
    out = []
    for i in range(0, len(sig), 40):
        fs = []
        for j, x in enumerate(sig[i:i + 40]): x.tofile(d + "/%d.raw" % j); fs.append("%d.raw" % j)
        r = subprocess.run([d + "/cry_cli.exe"] + fs, cwd=d, env=env, capture_output=True, text=True, check=True).stdout.splitlines(); size = r[0]
        for l in r[1:]: a, w, p, lv, st = l.split(); out.append((i + int(a), int(w), float(p), float(lv), int(st)))
    dp = dl = ds = 0; tot = 0; hi = 0
    for i, x in enumerate(sig):
        L = logmel(x.astype(np.float32) / 32768); P = torch.sigmoid(m(norm(windows(L)))).detach().numpy(); C = [o for o in out if o[0] == i]
        assert [o[1] for o in C] == list(range(1, len(P) + 1)), (i, len(C), len(P))
        e = ((torch.exp(L) - _eps) * torch.from_numpy(LEVEL_W)).sum(1).numpy(); cf = Confirm(ck["thr"], ck["K"], ck["M"], ck["OFF"])
        for k, o in enumerate(C):
            dp = max(dp, abs(o[2] - P[k])); lv = 10 * np.log10(max(0, e[k * STRIDE:(k + 1) * STRIDE].mean()) + 1e-12); tot += 1; hi += P[k] > .5
            if lv > -75: dl = max(dl, abs(lv - o[3]))
            ds += cf.update(P[k]) != o[4]
    print(size); print("clips %d (+3 extreme signals: zeros, full-scale DC, full-scale noise), windows %d, of them p>0.5: %d" % (n, tot, hi))
    print("largest |p_C - p_Python| = %.6f ; largest level difference = %.4f dB ; confirmation state differences = %d" % (dp, dl, ds))
    # Cortex-M4 build for the code and table size
    G = T + "toolchain-gccarmnoneeabi/bin/arm-none-eabi-"
    subprocess.run([G + "gcc.exe", "-std=c99", "-mcpu=cortex-m4", "-mthumb", "-mfpu=fpv4-sp-d16", "-mfloat-abi=hard", "-O2", "-Wall", "-Wextra", "-Wdouble-promotion", "-Werror", "-ffunction-sections", "-c", E + "cry_detect.c", "-o", d + "/m4.o"], check=True)
    print(subprocess.run([G + "size.exe", d + "/m4.o"], capture_output=True, text=True).stdout)
    a, b, c = ck["c"]; fft = 8 * 128 * 10 + 512 * 4 + 2 * 116 * 22     # rough float operations per 32 ms frame
    mac = 256 * 25 * a + 64 * 9 * a + 64 * a * b + 16 * 9 * b + 16 * b * c + 16 * 9 * c + 16 * c * c
    print("ESTIMATE only (not measured on the board): %d float ops per frame, %d multiply-adds per inference; at 5-12 cycles/op and 168 MHz: frame %.2f-%.2f ms, inference %.1f-%.1f ms"
          % (fft, mac, fft * 5 / 168e3, fft * 12 / 168e3 + 32 * .003, mac * 5 / 168e3, mac * 12 / 168e3))
_eps = torch.from_numpy(EPS)
main()
