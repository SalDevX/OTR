"""
Train a small LSTM on the J-A core. Feasibility gate only -- offline, nowhere
near the plugin path.

WINDOW LENGTH, JUSTIFIED BY MEASUREMENT RATHER THAN ASSUMED
-----------------------------------------------------------
The brief expected a seconds-long memory horizon. Measured (neural_data.py [3])
it is not: joining two opposite saturation histories to a common suffix, the
difference in H falls under 5% of the suffix's own range within

    probe 0.02 T -> 35 ms      probe 0.35 T -> 4 ms
    probe 0.05 T -> 21 ms      probe 0.80 T -> 1 ms
    probe 0.10 T -> 10 ms      probe 1.50 T -> 0 ms

and is identically zero by 1.5 s in every case. That is what J-A says it should
be: it is a first-order ODE in B whose entire state is the scalar M, and the
irreversible term pulls M towards the anhysteretic curve over a field scale of
k = 47.7 A/m, so any excursion comparable to k re-anchors the state. The
seconds-long drift in milestone3 s3 is a property of the *circuit* around the
core -- the DC path and the bypass time constants -- not of the constitutive
law being modelled here.

So the horizon is ~35 ms worst case, and:

  * TBPTT window 2048 samples = 46.4 ms, longer than the worst-case horizon,
    so gradients span the full memory of the system.
  * Segments 8192 samples (186 ms) with the first 2048 masked out of the loss.
    After 46.4 ms the state is fully determined by the input regardless of what
    the LSTM was initialised to, so the unmasked part is trained against correct
    state rather than against a warmup transient. The short horizon is what
    makes segments this size legitimate.

The horizon being short is a genuine result, not a convenience: it means the
window is not the binding constraint. If this fails, the cause is capacity or
accumulated state drift, not truncation.
"""

import argparse
import os
import sys
import time

import numpy as np
import torch
import torch.nn as nn

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
# batch 64 x hidden 40 is small: 4 threads measured 2x SLOWER than 2
# (33k vs 75k sample-steps/s), so the default is actively wrong here.
torch.set_num_threads(2)

import neural_data as nd
from ja import DB_EPS

WIN = 2048           # TBPTT window: 46.4 ms > the measured 35 ms horizon
WARM = 2048          # state is input-determined after this, so mask it
SEG = 8192           # 186 ms: warmup + 3 full windows of supervised loss
DB_SCALE = 20.0 / nd.BS


def features(b):
    """[B/Bs, dB scaled, smooth branch direction].

    The third is tanh(dB/DB_EPS), the same smooth sign(dH) the solver uses. It
    is an instantaneous function of the input and gives away no history -- the
    memory lives in M, not in the branch selector -- but it saves the net from
    having to resolve a sign flip at a 2e-5 T scale, which is a discretisation
    detail rather than the hysteresis under test.
    """
    db = np.empty_like(b)
    db[0] = 0.0
    db[1:] = b[1:] - b[:-1]
    return np.stack([b / nd.BS, db * DB_SCALE, np.tanh(db / DB_EPS)], axis=-1)


class Net(nn.Module):
    def __init__(self, hidden=40, nin=3):
        super().__init__()
        self.lstm = nn.LSTM(nin, hidden, batch_first=True)
        self.out = nn.Linear(hidden, 1)

    def forward(self, x, state=None):
        y, state = self.lstm(x, state)
        return self.out(y).squeeze(-1), state


CACHE = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                     "neural_gt_cache.npz")


def raw_clips():
    """Per-clip (features, target). Cached, because the J-A integrator runs at
    ~8k samples/s and this is 59 s of audio."""
    if os.path.exists(CACHE):
        z = np.load(CACHE)
        return [(z["f%d" % i], z["y%d" % i]) for i in range(int(z["n"]))]
    out, store = [], {}
    for i, (_, b) in enumerate(nd.train_clips()):
        _, _, y = nd.ground_truth(b)
        f = features(b)
        out.append((f, y))
        store["f%d" % i], store["y%d" % i] = f.astype(np.float32), y.astype(np.float32)
    store["n"] = np.array(len(out))
    np.savez_compressed(CACHE, **store)
    return out


def segments(seg=SEG, stride=SEG // 2):
    xs, ys = [], []
    for f, y in raw_clips():
        for s in range(0, len(y) - seg + 1, stride):
            xs.append(f[s:s + seg])
            ys.append(y[s:s + seg])
    return (torch.tensor(np.array(xs), dtype=torch.float32),
            torch.tensor(np.array(ys), dtype=torch.float32))


def run_stateful(net, x, win=WIN):
    """Whole sequence through the net in windows, state carried, detached
    between windows -- truncated BPTT."""
    outs, st = [], None
    for s in range(0, x.shape[1], win):
        o, st = net(x[:, s:s + win], st)
        st = (st[0].detach(), st[1].detach())
        outs.append(o)
    return torch.cat(outs, dim=1)


def _hms(s):
    s = int(max(0, s))
    if s >= 3600:
        return "%dh%02dm" % (s // 3600, (s % 3600) // 60)
    return "%dm%02ds" % (s // 60, s % 60) if s >= 60 else "%ds" % s


def train(epochs=80, hidden=40, batch=64, lr=5e-3, seed=0, out="neural_core.pt"):
    torch.manual_seed(seed)
    np.random.seed(seed)

    t0 = time.time()
    print("  training data (simulator as data generator)%s"
          % ("" if os.path.exists(CACHE) else " -- generating, ~4 min"))
    xs, ys = segments()
    print("      %d segments of %.0f ms   %.1f s of audio   %.0f s"
          % (len(xs), 1e3 * SEG / nd.FS, len(xs) * SEG / nd.FS, time.time() - t0))

    # a small held-in validation split, purely to watch for overfitting;
    # the pass criteria are decided on eval_clips(), which is disjoint
    n_val = max(1, len(xs) // 10)
    perm = torch.randperm(len(xs))
    vi, ti = perm[:n_val], perm[n_val:]

    net = Net(hidden)
    npar = sum(p.numel() for p in net.parameters())
    print("      LSTM hidden %d   %d parameters" % (hidden, npar))

    print("      %d epochs, batch %d, TBPTT window %d (%.1f ms)"
          % (epochs, batch, WIN, 1e3 * WIN / nd.FS))

    t_train = time.time()
    opt = torch.optim.Adam(net.parameters(), lr=lr)
    sched = torch.optim.lr_scheduler.CosineAnnealingLR(opt, epochs)
    lossf = nn.MSELoss()

    best = float("inf")
    for ep in range(epochs):
        net.train()
        idx = ti[torch.randperm(len(ti))]
        tot, nb = 0.0, 0
        for s in range(0, len(idx), batch):
            j = idx[s:s + batch]
            opt.zero_grad()
            pred = run_stateful(net, xs[j])
            loss = lossf(pred[:, WARM:], ys[j][:, WARM:])
            loss.backward()
            torch.nn.utils.clip_grad_norm_(net.parameters(), 1.0)
            opt.step()
            tot += loss.item()
            nb += 1
        sched.step()

        net.eval()
        with torch.no_grad():
            vp = run_stateful(net, xs[vi])
            vl = lossf(vp[:, WARM:], ys[vi][:, WARM:]).item()
        star = ""
        if vl < best:
            best = vl
            star = "*"
            torch.save({"state": net.state_dict(), "hidden": hidden}, out)
        # every epoch, with a bar: the run is ~an hour and silence for five
        # epochs at a time makes it impossible to tell progress from a hang
        done = ep + 1
        rate = (time.time() - t_train) / done
        n = int(round(24 * done / epochs))
        print("      epoch %3d   train %.3e   val %.3e   [%s%s] %3.0f%%  %.0fs/ep  eta %s  %s"
              % (ep, tot / nb, vl, "#" * n, "-" * (24 - n),
                 100.0 * done / epochs, rate,
                 _hms(rate * (epochs - done)), star), flush=True)

    print("      best val MSE %.3e   saved %s   %.0f s total"
          % (best, out, time.time() - t0))
    return npar


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--epochs", type=int, default=80)
    ap.add_argument("--hidden", type=int, default=40)
    ap.add_argument("--out", default="neural_core.pt")
    a = ap.parse_args()
    print("  transformer-neural feasibility gate: training\n")
    train(epochs=a.epochs, hidden=a.hidden, out=a.out)
