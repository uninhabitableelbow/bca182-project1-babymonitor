"""Pack a trained model with its threshold and confirmation rule: python make_final.py RUN_NAME thr K M out.pt "note" """
import sys
from common import *
import train as T
n, thr, K, M, out, note = sys.argv[1:7]; m = T.build(n.split("_")[0]); m.load_state_dict(torch.load(T.RUN + n + ".pt", weights_only=True))
torch.save(dict(c=list(m.c), state=m.state_dict(), thr=float(thr), K=int(K), M=int(M), OFF=4, note=note), out)
