"""Fetch the public archives used by the cry classifier (never into the repo).

usage: python download.py [dest]     default dest = C:/Users/Administrator/bca182-tools/datasets
Each archive goes to its own folder. MD5 is checked where the source publishes one;
otherwise the size and SHA-256 seen are recorded in downloads.json.
FSD50K audio is fetched clip by clip with fetch_fsd50k.py.
"""
import hashlib, json, os, sys, tarfile, zipfile
import requests

DEST = sys.argv[1] if len(sys.argv) > 1 else "C:/Users/Administrator/bca182-tools/datasets"
Z = "https://zenodo.org/api/records/4060432/files/%s/content"
# ESC-50 and donateacry are pinned to a commit so the bytes do not change.
ITEMS = [  # folder, file name, url, published md5 or None
    ("esc50", "esc50.zip", "https://github.com/karolpiczak/ESC-50/archive/33c8ce9eb2cf0b1c2f8bcf322eb349b6be34dbb6.zip", None),
    ("donateacry", "donateacry.zip", "https://github.com/gveres/donateacry-corpus/archive/6baf5aca0460964ad072653585837f968a87c2af.zip", None),
    ("minilibri", "dev-clean-2.tar.gz", "https://www.openslr.org/resources/31/dev-clean-2.tar.gz",
     "6d7ab67ac6a1d2c993d050e16d61080d"),
    ("fsd50k", "FSD50K.metadata.zip", Z % "FSD50K.metadata.zip", "b9ea0c829a411c1d42adb9da539ed237"),
    ("fsd50k", "FSD50K.ground_truth.zip", Z % "FSD50K.ground_truth.zip", "ca27382c195e37d2269c4c866dd73485"),
]

def main():
    log = {}
    for folder, name, url, md5 in ITEMS:
        d = os.path.join(DEST, folder); os.makedirs(d, exist_ok=True)
        p = os.path.join(d, name)
        if not os.path.exists(p):
            print("get", url, flush=True)
            with requests.get(url, stream=True, timeout=60) as r:
                r.raise_for_status()
                with open(p + ".part", "wb") as f:
                    for b in r.iter_content(1 << 20): f.write(b)
            os.replace(p + ".part", p)
        m, s = hashlib.md5(), hashlib.sha256()
        with open(p, "rb") as f:
            for b in iter(lambda: f.read(1 << 20), b""): m.update(b); s.update(b)
        if md5 and m.hexdigest() != md5:
            sys.exit("MD5 mismatch for %s: %s" % (p, m.hexdigest()))
        log[name] = dict(url=url, bytes=os.path.getsize(p), md5=m.hexdigest(), sha256=s.hexdigest(), md5_checked=bool(md5))
        out = os.path.join(d, "x_" + name.split(".")[0] + ("_" + name.split(".")[1] if name.startswith("FSD") else ""))
        if not os.path.exists(out):
            if p.endswith(".zip"):
                with zipfile.ZipFile(p) as z: z.extractall(out)
            else:
                with tarfile.open(p) as t: t.extractall(out, filter="data")
        json.dump(log, open(os.path.join(DEST, "downloads.json"), "w"), indent=1)
        print("ok", name, log[name]["bytes"], flush=True)

main()
