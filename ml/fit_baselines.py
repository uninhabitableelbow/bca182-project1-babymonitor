"""Choose the settings of the two baselines on the VALIDATION clips only, with the same rule for both (best clip F1).
Writes baselines.json for evaluate_test.py. The test split is not read."""
import json, pickle
from common import *
import train as T

V = pickle.load(open(T.RUN + "val.pkl", "rb")); cry = np.array([v["cry"] for v in V])
def best(P, thrs):
    out = None
    for K, M in ((2, 2), (2, 3), (3, 3), (3, 4), (4, 5), (4, 6), (3, 5)):
        for t in thrs:
            d, _ = T.clip_eval(P, V, t, K, M); tp = int((d & cry).sum()); fp = int((d & ~cry).sum()); fn = int((cry & ~d).sum())
            r = dict(f1=2 * tp / max(1, 2 * tp + fp + fn), recall=tp / (tp + fn), precision=tp / max(1, tp + fp), thr=round(float(t), 3), K=K, M=M)
            if out is None or r["f1"] > out["f1"]: out = r
    return out

W = [windows(v["L"]) for v in V]; rule = None
for prom in (12, 16, 20, 24):
    for lo in (0, 3, 6):
        for hi in (15, 20, 26, 31):
            r = best([rule_score(w, prom, lo, hi) for w in W], np.arange(.1, .85, .1))
            if rule is None or r["f1"] > rule["f1"]: rule = dict(r, args=[prom, lo, hi])
m = T.build("lr"); m.load_state_dict(torch.load(T.RUN + "lr_0.pt", weights_only=True))
lr = best([T.predict(m, v["L"]) for v in V], np.arange(.3, .96, .05))
print("rule", rule); print("lr", lr)
out = [dict(name="lr", file="lr_0.pt", thr=lr["thr"], K=lr["K"], M=lr["M"], validation=lr), dict(name="rule", args=rule["args"], thr=rule["thr"], K=rule["K"], M=rule["M"], validation=rule)]
json.dump(out, open(HERE + "/results/baselines.json", "w"), indent=1)
