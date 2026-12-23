"""Listen for about 2.5 minutes; keep the clips that are clearly louder than the room."""
import sys, time, wave, serial, numpy as np
out = sys.argv[1]; s = serial.Serial("COM3", 460800, timeout=0.3)
s.write(b"1"); time.sleep(0.5); s.reset_input_buffer()
t0, base, kept, n = time.time(), [], 0, 0
while time.time() - t0 < 150 and kept < 8:
    s.reset_input_buffer(); s.write(b"r"); b, t = b"", time.time()
    while b"\nEND\n" not in b and time.time() - t < 8: b += s.read(4096)
    j = b.find(b"REC"); k = b.find(b"\n", j) + 1; raw = b[k:k + 96000]
    if j < 0 or len(raw) != 96000: print("bad clip", len(raw), flush=True); continue
    n += 1; x = np.frombuffer(raw, "<i2").reshape(-1, 2).astype(float); d = (x[:, 0] - x[:, 1])[2000:]; d -= d.mean(); r = d.std()
    base.append(r); quiet = np.median(sorted(base)[: max(3, len(base) // 2)])
    f = np.abs(np.fft.rfft(d * np.hanning(len(d)))) ** 2; fr = np.fft.rfftfreq(len(d), 1 / 15997)
    voice = f[(fr > 250) & (fr < 4000)].sum() / f.sum(); loud = r > 3 * quiet
    print(f"{time.time()-t0:5.0f}s rms {r:7.1f} room {quiet:6.1f} peak {np.abs(d).max():6.0f} 250-4000Hz {100*voice:3.0f}% clip {np.mean(np.abs(x)>32000)*100:.2f}% {'<-- SOUND' if loud else ''}", flush=True)
    if loud:
        kept += 1
        with wave.open(f"{out}/heard{kept}.wav", "wb") as w:
            w.setnchannels(2); w.setsampwidth(2); w.setframerate(15997); w.writeframes(raw)
print("done, clips", n, "loud", kept)
