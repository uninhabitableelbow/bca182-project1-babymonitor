"""Record 1.5 s clips from the mictest firmware. usage: capture.py OUTDIR CMDS [--flash firmware.bin F:/]
CMDS: letters sent in order; each 'r' saves one clip."""
import sys, time, shutil, wave, serial, numpy as np
out, cmds = sys.argv[1], sys.argv[2]
s = serial.Serial("COM3", 460800, timeout=0.3)
if "--flash" in sys.argv:
    i = sys.argv.index("--flash"); s.reset_input_buffer()
    shutil.copyfile(sys.argv[i + 1], sys.argv[i + 2] + "firmware.bin")
    t, b = time.time(), b""
    while time.time() - t < 20 and b"codec" not in b: b += s.read(200)
    print("boot:", b[-80:])
mode = "1"
def read_until(tok, limit):
    b, t = b"", time.time()
    while tok not in b and time.time() - t < limit: b += s.read(4096)
    return b
for k, c in enumerate(cmds):
    s.reset_input_buffer(); s.write(c.encode())
    if c != "r":
        print(repr(read_until(b"\n", 1))); time.sleep(0.4)
        if c in "12d": mode = c
        continue
    b = read_until(b"\nEND\n", 8); j = b.find(b"REC"); n = b.find(b"\n", j) + 1
    print(b[j:n]); raw = b[n:n + 96000]
    if len(raw) != 96000: print("SHORT", len(raw)); continue
    x = np.frombuffer(raw, "<i2").reshape(-1, 2).astype(float)
    L, R = x[2000:, 0], x[2000:, 1]
    for name, v in (("L", L), ("R", R), ("L-R", L - R)):
        a = v - v.mean(); f = np.abs(np.fft.rfft(a * np.hanning(len(a)))) ** 2; fr = np.fft.rfftfreq(len(a), 1 / 15997)
        print(f"  mode {mode} {name:4} dc {v.mean():7.1f} rms {a.std():7.1f} peak {np.abs(a).max():6.0f} strongest {fr[f.argmax()]:.0f} Hz")
    print("  corr L,R %.3f" % np.corrcoef(L, R)[0, 1])
    with wave.open(f"{out}/clip{k:02d}_{mode}.wav", "wb") as w:
        w.setnchannels(2); w.setsampwidth(2); w.setframerate(15997); w.writeframes(raw)
