"""Download the chosen FSD50K clips (python fetch_fsd50k.py). Safe to run again: finished clips are skipped."""
import os, sys, time
from concurrent.futures import ThreadPoolExecutor
import fsdzip, sources

out = sources.DS + "fsd50k/clips/"; os.makedirs(out, exist_ok=True)
sel = sources.fsd_select()
idx = {w: fsdzip.index(w, sources.DS + "fsd50k") for w in ("dev", "eval")}
print(len(sel), "clips,", sum(idx[w][i][4] for i, w, *_ in sel) // 2**20, "MB", flush=True)
bad = []
def job(s):
    i, w = s[0], s[1]; p = out + i + ".wav"
    if os.path.exists(p): return
    try:
        d = fsdzip.fetch(w, idx[w][i])
        open(p + ".part", "wb").write(d); os.replace(p + ".part", p)
    except Exception as e: bad.append((i, repr(e)))
with ThreadPoolExecutor(4) as ex:
    for n, _ in enumerate(ex.map(job, sel)):
        if n % 200 == 0: print(n, time.strftime("%H:%M:%S"), flush=True)
print("failed:", bad)
