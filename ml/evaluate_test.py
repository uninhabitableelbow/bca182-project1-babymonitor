"""Final test. Reads the locked test split. Every run is recorded in results/test_set_usage.log.
python evaluate_test.py final.pt baselines.json"""
import datetime, json, pickle, sys
from common import *
from sim import board_stream, colored_noise
import train as T
from sklearn.metrics import roc_auc_score

def measures(P, V, thr, K, M, OFF):
    cry = np.array([v["cry"] for v in V]); ver = np.array([v["src"] != "donateacry-corpus" for v in V]); d, fe = T.clip_eval(P, V, thr, K, M, OFF); sec = np.array([v["sec"] for v in V])
    p = np.concatenate(P); l = np.concatenate([v["lab"] for v in V]); k = l >= 0; w = p[k] >= thr; y = l[k] == 1
    def pack(tp, fn, fp, tn): return dict(TP=int(tp), FN=int(fn), FP=int(fp), TN=int(tn), precision=tp / max(1, tp + fp), recall=tp / max(1, tp + fn), f1=2 * tp / max(1, 2 * tp + fp + fn))
    ty = np.array([v["type"] for v in V]); lat = []
    for q, v in zip(P, V):
        if v["cry"]:
            c = Confirm(thr, K, M, OFF); on = [i for i, z in enumerate(q) if c.update(z) == 2]; a = np.nonzero(v["lab"] == 1)[0]
            if on and len(a): lat.append((on[0] + 1) * STRIDE * N / SR - 1.0)
    return dict(window=dict(pack((w & y).sum(), (~w & y).sum(), (w & ~y).sum(), (~w & ~y).sum()), auc=float(roc_auc_score(y, p[k])), unclear_windows_left_out=int((~k).sum())),
                clip=pack((d & cry).sum(), (~d & cry).sum(), (d & ~cry).sum(), (~d & ~cry).sum()),
                recall_verified_label_sources=[int((d & cry & ver).sum()), int((cry & ver).sum())], recall_donateacry=[int((d & cry & ~ver).sum()), int((cry & ~ver).sum())],
                non_cry_hours=float(sec[~cry].sum() / 3600), false_events=int(fe[~cry].sum()), false_events_per_hour=float(fe[~cry].sum() / (sec[~cry].sum() / 3600)),
                median_s_from_clip_start_to_crying=float(np.median(lat)) if lat else None,
                by_type={t: dict(clips=int((ty == t).sum()), groups=len({v["group"] for v in V if v["type"] == t}), minutes=round(float(sec[ty == t].sum() / 60), 1), flagged=int(d[ty == t].sum())) for t in sorted(set(ty))},
                missed_cries=[v["id"] for v, a in zip(V, d) if v["cry"] and not a], false_alarms=[(v["id"], v["type"], round(float(q.max()), 2)) for v, a, q in zip(V, d, P) if a and not v["cry"]])

def main():
    ck = torch.load(sys.argv[1], weights_only=True); base = json.load(open(sys.argv[2]))
    clips = [c for c in pickle.load(open(CACHE + "clips.pkl", "rb")) if c["split"] == "test"]; A = np.load(CACHE + "audio.npy", mmap_mode="r")
    log = HERE + "/results/test_set_usage.log"; open(log, "a").write("%s evaluate_test.py %s\n" % (datetime.datetime.now().isoformat(timespec="seconds"), os.path.basename(sys.argv[1])))
    R = dict(test_set_used_times=sum(1 for _ in open(log)), rule=dict(threshold=ck["thr"], K=ck["K"], M=ck["M"], OFF=ck["OFF"]))
    m = Net(tuple(ck["c"])); m.load_state_dict(ck["state"])
    for name, sim in (("simulated_board_condition", True), ("clean_audio", False)):
        V = [board_stream(c, A, sim) for c in clips]; R[name] = measures([T.predict(m, v["L"]) for v in V], V, ck["thr"], ck["K"], ck["M"], ck["OFF"])
        if sim:
            for b in base:
                if b["name"] == "rule": P = [rule_score(windows(v["L"]), *b["args"]) for v in V]
                else: q = T.build(b["name"]); q.load_state_dict(torch.load(T.RUN + b["file"], weights_only=True)); P = [T.predict(q, v["L"]) for v in V]
                r = measures(P, V, b["thr"], b["K"], b["M"], 4); R["baseline_" + b["name"]] = {k: r[k] for k in ("window", "clip", "false_events_per_hour")}
    rng = np.random.default_rng(77); ev = 0; mx = 0          # synthetic room noise, 1 hour
    for i in range(60):
        L = logmel(np.round(np.clip(colored_noise(SR * 60, rng) * 10 ** (rng.uniform(-6, 8) / 20), -1, 1) * 32767) / 32768); p = T.predict(m, L); mx = max(mx, float(p.max())); ev += T.clip_eval([p], [0], ck["thr"], ck["K"], ck["M"], ck["OFF"])[1][0]
    R["synthetic_room_noise_1h"] = dict(false_events=int(ev), highest_p=mx)
    json.dump(R, open(HERE + "/results/test.json", "w"), indent=1); print(json.dumps(R, indent=1))
main()
