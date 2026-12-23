"""Read single clips out of the FSD50K split ZIP files on Zenodo with HTTP range requests.

Only the clips we need are downloaded (about 1 GB instead of 30 GB). Each clip is checked with the
CRC-32 stored in the archive.
"""
import os, pickle, struct, time, zlib
import requests

BASE = "https://zenodo.org/api/records/4060432/files/%s/content"
PARTS = {"dev": ["FSD50K.dev_audio.z0%d" % i for i in range(1, 6)] + ["FSD50K.dev_audio.zip"],
         "eval": ["FSD50K.eval_audio.z01", "FSD50K.eval_audio.zip"]}
SIZES = {"FSD50K.dev_audio.zip": 2306663327, "FSD50K.eval_audio.zip": 3037675767}
FULL = 3221225472
S = requests.Session()

def get_range(name, a, b):
    """bytes a..b inclusive"""
    for k in range(8):
        try:
            r = S.get(BASE % name, headers={"Range": "bytes=%d-%d" % (a, b)}, timeout=60)
            if r.status_code == 206 and len(r.content) == b - a + 1:
                if int(r.headers.get("x-ratelimit-remaining", 99)) < 5:
                    time.sleep(max(1, int(r.headers.get("x-ratelimit-reset", 0)) - time.time()) if r.headers.get("x-ratelimit-reset") else 20)
                return r.content
            wait = 30 if r.status_code == 429 else 3 * (k + 1)
        except requests.RequestException:
            wait = 5 * (k + 1)
        time.sleep(wait)
    raise IOError("range failed %s %d-%d" % (name, a, b))

def index(which, cache):
    p = os.path.join(cache, "index_%s.pkl" % which)
    if os.path.exists(p):
        return pickle.load(open(p, "rb"))
    last = PARTS[which][-1]; size = SIZES[last]
    tail = get_range(last, size - 70000, size - 1)
    i = tail.rfind(b"PK\x05\x06")
    n, cdsize, cdoff = struct.unpack("<HII", tail[i + 10:i + 20])
    cd = get_range(last, cdoff, cdoff + cdsize - 1)
    out, q = {}, 0
    while cd[q:q + 4] == b"PK\x01\x02":
        method, = struct.unpack("<H", cd[q + 10:q + 12])
        crc, csize, usize, nl, xl, cl, disk = struct.unpack("<IIIHHHH", cd[q + 16:q + 36])
        off, = struct.unpack("<I", cd[q + 42:q + 46])
        name = cd[q + 46:q + 46 + nl].decode()
        if name.endswith(".wav"):
            out[os.path.basename(name)[:-4]] = (disk, off, method, crc, csize, usize, nl)
        q += 46 + nl + xl + cl
    assert len(out) in (n, n - 1, n - 2), (len(out), n)
    pickle.dump(out, open(p, "wb"))
    return out

def fetch(which, entry):
    disk, off, method, crc, csize, usize, nl = entry
    need, buf = 30 + nl + 64 + csize, b""
    d = disk
    while len(buf) < need and d < len(PARTS[which]):
        name = PARTS[which][d]
        end = min(SIZES.get(name, FULL) - 1, off + need - len(buf) - 1)
        buf += get_range(name, off, end)
        d, off = d + 1, 0
    assert buf[:4] == b"PK\x03\x04"
    a, b = struct.unpack("<HH", buf[26:30])
    raw = buf[30 + a + b:30 + a + b + csize]
    data = zlib.decompress(raw, -15) if method == 8 else raw
    if zlib.crc32(data) != crc:
        raise IOError("bad crc")
    return data
