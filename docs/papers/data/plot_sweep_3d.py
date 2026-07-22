#!/usr/bin/env python3
"""Render the cross-process language x transport sweep (docs/papers/data/sweep_3d.csv).

Enabled by the 2026-07-21 measurability fixes (at-sink steady-state timing,
zenoh backpressure, clean teardown).  Produces:

  fig_perf_transport.{pdf,png}  : per-transport-regime cost distribution over the
                                  64 language triples (inproc vs shm vs zenoh) —
                                  the "what does crossing a process boundary cost"
                                  view, the previously-unmeasurable axis.
  fig_perf_cube_shm.{pdf,png}   : the init x ctrl x dev cube for the shm regime
                                  (cross-process), colour = us/txn — the cross-
                                  process analogue of the in-proc cube.

All numbers are federation per-frame wall time at the SINK: time-sync-bound, so
this is an ORDERING/envelope, not a transport micro-benchmark.
"""
import csv, os
import numpy as np
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
from mpl_toolkits.mplot3d import Axes3D  # noqa: F401

HERE = os.path.dirname(os.path.abspath(__file__))
FIG  = os.path.join(HERE, "..", "figures")
os.makedirs(FIG, exist_ok=True)
us = lambda ns: ns / 1000.0

rows = []
with open(os.path.join(HERE, "sweep_3d.csv")) as f:
    for r in csv.DictReader(f):
        if r["ok"] != "1" or r["ns_per_txn"] in ("NA", ""):
            continue
        rows.append((r["hop1"], r["init"], r["ctrl"], r["dev"], float(r["ns_per_txn"])))

REGIMES = ["inproc", "shm", "zenoh"]
present = [g for g in REGIMES if any(r[0] == g for r in rows)]
by_regime = {g: sorted(us(r[4]) for r in rows if r[0] == g) for g in present}

# ---- transport-regime distribution (box + jitter) ------------------------
fig, ax = plt.subplots(1, 1, figsize=(7.0, 4.2))
data = [by_regime[g] for g in present]
bp = ax.boxplot(data, tick_labels=[f"{g}\n(n={len(by_regime[g])})" for g in present],
                showfliers=False, widths=0.5, patch_artist=True)
cols = {"inproc": "#55a868", "shm": "#4c72b0", "zenoh": "#c44e52"}
for patch, g in zip(bp["boxes"], present):
    patch.set_facecolor(cols.get(g, "0.6")); patch.set_alpha(0.35)
for i, g in enumerate(present, start=1):
    ys = by_regime[g]
    xs = np.random.normal(i, 0.06, size=len(ys))
    ax.scatter(xs, ys, s=14, color=cols.get(g, "0.4"), alpha=0.6, edgecolors="none")
    ax.annotate(f"median {np.median(ys):.0f} us", xy=(i, np.median(ys)),
                xytext=(i + 0.22, np.median(ys)), fontsize=8, va="center")
ax.set_yscale("log")
ax.set_ylabel("us per txn (log) - federation @ sink")
ax.set_title("Federation cost by transport regime (64 language triples each)")
fig.tight_layout()
fig.savefig(os.path.join(FIG, "fig_perf_transport.pdf"))
fig.savefig(os.path.join(FIG, "fig_perf_transport.png"), dpi=130)
print("wrote fig_perf_transport.{pdf,png}")

# ---- ranked strip: EVERY triple, best->worst, per regime -----------------
# One row of bars per regime; all 64 (or fewer for zenoh) language triples
# sorted cheapest->dearest, coloured by CONTROLLER language (the dominant role),
# best/worst annotated.  This is the continuum view — not just the corners.
from matplotlib.patches import Patch
def canon(l): return "sc" if l == "systemc" else l
CLR = {"sc": "#c44e52", "rust": "#55a868", "fmi": "#4c72b0", "python": "#8172b3"}
regime_rows = {g: sorted([(canon(r[1]), canon(r[2]), canon(r[3]), us(r[4]))
                          for r in rows if r[0] == g], key=lambda t: t[3])
               for g in present}
figR, axes = plt.subplots(len(present), 1, figsize=(8.5, 2.5 * len(present)),
                          squeeze=False)
for axi, g in zip(axes[:, 0], present):
    srt = regime_rows[g]
    y = [t[3] for t in srt]
    x = range(len(y))
    axi.bar(x, y, color=[CLR[t[1]] for t in srt], width=1.0)
    axi.set_yscale("log")
    axi.set_ylabel("us/txn (log)")
    axi.set_title(f"{g}: {len(y)} triples, best -> worst (colour = controller)")
    if y:
        b, w = srt[0], srt[-1]
        axi.annotate(f"{b[0]}/{b[1]}/{b[2]}\n{b[3]:.0f}", xy=(0, b[3]),
                     xytext=(len(y) * 0.02, b[3] * 2.0), fontsize=7,
                     arrowprops=dict(arrowstyle="->", lw=0.6))
        axi.annotate(f"{w[0]}/{w[1]}/{w[2]}\n{w[3]:.0f}", xy=(len(y) - 1, w[3]),
                     xytext=(len(y) * 0.70, w[3] * 0.4), fontsize=7,
                     arrowprops=dict(arrowstyle="->", lw=0.6))
axes[-1, 0].set_xlabel("language triple (init x ctrl x dev), sorted best -> worst")
axes[0, 0].legend(handles=[Patch(color=CLR[l], label=f"{l} ctrl") for l in ["rust", "fmi", "sc", "python"]],
                  fontsize=7, ncol=4, loc="upper left")
figR.tight_layout()
figR.savefig(os.path.join(FIG, "fig_perf_ranked.pdf"))
figR.savefig(os.path.join(FIG, "fig_perf_ranked.png"), dpi=130)
print("wrote fig_perf_ranked.{pdf,png}")

# ---- shm cross-process cube ----------------------------------------------
LANGS = ["rust", "fmi", "sc", "python"]
shm = [(canon(r[1]), canon(r[2]), canon(r[3]), r[4]) for r in rows if r[0] == "shm"]
if shm:
    # order axes by controller marginal cost (cheapest first), as the inproc cube does
    ctrl_mean = {l: np.mean([t for a, b, c, t in shm if b == l] or [0]) for l in LANGS}
    ORDER = sorted(LANGS, key=lambda l: ctrl_mean[l])
    idx = {l: i for i, l in enumerate(ORDER)}
    fig3 = plt.figure(figsize=(8.0, 6.6))
    ax = fig3.add_subplot(111, projection="3d")
    xs = [idx[a] for a, b, c, t in shm]
    ys = [idx[b] for a, b, c, t in shm]
    zs = [idx[c] for a, b, c, t in shm]
    cs = [us(t)  for a, b, c, t in shm]
    p = ax.scatter(xs, ys, zs, c=cs, cmap="viridis_r", s=90,
                   norm=matplotlib.colors.LogNorm(vmin=min(cs), vmax=max(cs)),
                   depthshade=True, edgecolors="0.3", linewidths=0.4)
    ax.set_xticks(range(4)); ax.set_xticklabels(ORDER)
    ax.set_yticks(range(4)); ax.set_yticklabels(ORDER)
    ax.set_zticks(range(4)); ax.set_zticklabels(ORDER)
    ax.set_xlabel("initiator"); ax.set_ylabel("controller"); ax.set_zlabel("device")
    ax.set_title("Cross-process (shm) federation cost (us/txn, log colour)\n"
                 "axes ordered cheapest->dearest by controller cost")
    cb = fig3.colorbar(p, ax=ax, shrink=0.6, pad=0.12); cb.set_label("us per txn (log)")
    ax.view_init(elev=22, azim=-58)
    fig3.tight_layout()
    fig3.savefig(os.path.join(FIG, "fig_perf_cube_shm.pdf"))
    fig3.savefig(os.path.join(FIG, "fig_perf_cube_shm.png"), dpi=130)
    print("wrote fig_perf_cube_shm.{pdf,png}")

# ---- console summary -----------------------------------------------------
print("\n-- median us/txn by transport regime --")
for g in present:
    v = by_regime[g]
    print(f"  {g:7s}: n={len(v):3d}  min={min(v):.0f}  median={np.median(v):.0f}  max={max(v):.0f}")
