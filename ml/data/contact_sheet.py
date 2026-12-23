"""Spectrogram sheet for checking labels by eye: python contact_sheet.py out.png split type|dac|ver [n] [skip]   (or: ids=a,b,c)"""
import pickle, sys
import numpy as np
from PIL import Image, ImageDraw
import sources as S
def sheet(out, sel, A, cols=5):
    W, H = 300, 130; im = Image.new("L", (cols * W, -(-len(sel) // cols) * H)); d = ImageDraw.Draw(im)
    for i, c in enumerate(sel):
        x = np.asarray(A[c["off"]:c["off"] + min(c["len"], 160000)], np.float32); n = max(1, len(x) // 400 - 2)
        f = np.stack([x[j * 400:j * 400 + 800] for j in range(n)]) * np.hanning(800); s = 20 * np.log10(np.abs(np.fft.rfft(f, 1024))[:, 6:230].T[::-1] + 1)
        s = np.clip((s - s.max() + 65) / 65, 0, 1) * 255; t = Image.fromarray(s.astype(np.uint8)).resize((min(W - 6, int(n * 1.0)), H - 16)); px, py = i % cols * W, i // cols * H
        im.paste(t, (px, py + 14)); d.text((px, py + 1), "%d %s %.0fs act%.1f" % (i, c["id"][:14] + c["id"][-12:], c["sec"], c["act"].sum() * .032), fill=255)
    im.save(out)
if __name__ == "__main__":
    A = np.load(S.DS + "cache/audio.npy", mmap_mode="r"); C = pickle.load(open(S.DS + "cache/clips.pkl", "rb"))
    if sys.argv[2].startswith("ids="): ids = sys.argv[2][4:].split(","); sel = [c for i in ids for c in C if c["id"] == i]
    else:
        k = sys.argv[3]; n = int(sys.argv[4]) if len(sys.argv) > 4 else 40; sk = int(sys.argv[5]) if len(sys.argv) > 5 else 0
        sel = [c for c in C if c["split"] == sys.argv[2] and (c["type"] == k or c["type"] == "cry" and (k == "dac") == (c["source"] == "donateacry-corpus") and k in ("dac", "ver"))]
        sel = sorted(sel, key=lambda c: S.h01("sheet" + c["id"]))[sk:sk + n]
    sheet(sys.argv[1], sel, A)
