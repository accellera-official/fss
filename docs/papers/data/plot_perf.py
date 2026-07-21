#!/usr/bin/env python3
"""Render the FSS perf figures from the measured CSVs.

  Panel B  -> fig_perf_panelB.{pdf,png}  : transport floor + language ranking
  3D view  -> fig_perf_3d.{pdf,png}       : init x ctrl x dev, colour = ns/txn

Data:
  transport_floor.csv          (transport_bench, per-hop send latency)
  inproc_language_sweep.csv    (platform_host, all in-proc, N=8000, ns_per_txn)
All in-proc numbers are federation per-frame wall time: time-sync-bound, so this
is an ORDERING/envelope, not a micro-benchmark.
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

# ---- load ----------------------------------------------------------------
floor = []
with open(os.path.join(HERE, "transport_floor.csv")) as f:
    for r in csv.DictReader(f):
        floor.append((r["transport"], float(r["ns_per_send"])))

rows = []
with open(os.path.join(HERE, "inproc_language_sweep.csv")) as f:
    for r in csv.DictReader(f):
        rows.append((r["init"], r["ctrl"], r["dev"], float(r["ns_per_txn"])))

LANGS = ["rust", "fmi", "sc", "python"]           # provisional; reorder by cost below
def marginal(role_idx):
    m = {}
    for l in LANGS:
        vals = [t for row in rows for t in [row[3]] if row[role_idx] == l]
        m[l] = np.mean(vals)
    return m
# order every axis by the CONTROLLER marginal (the dominant role) so best->worst reads left/low
ctrl_mean = marginal(1)
ORDER = sorted(LANGS, key=lambda l: ctrl_mean[l])   # cheapest first
idx = {l: i for i, l in enumerate(ORDER)}
us = lambda ns: ns / 1000.0

# ---- Panel B: language cost ordering (all 64 triples, best->worst) --------
from matplotlib.patches import Patch
fig, axL = plt.subplots(1, 1, figsize=(8.5, 4.2))
srt = sorted(rows, key=lambda r: r[3])
y = [us(r[3]) for r in srt]
x = range(len(y))
cmap = {ORDER[0]: "#55a868", ORDER[1]: "#4c72b0", ORDER[2]: "#c44e52", ORDER[3]: "#8172b3"}
cols = [cmap[r[1]] for r in srt]
axL.bar(x, y, color=cols, width=1.0)
axL.set_yscale("log")
axL.set_ylabel("us per txn (log) - in-proc federation")
axL.set_xlabel("64 language triples (init x ctrl x dev), sorted best -> worst")
axL.set_title("Federation cost ordering (colour = controller language)")
axL.legend(handles=[Patch(color=cmap[l], label=f"{l} controller") for l in ORDER],
           fontsize=8, title="controller", title_fontsize=8, loc="upper left")
best, worst = srt[0], srt[-1]
axL.annotate(f"{best[0]}/{best[1]}/{best[2]}\n{us(best[3]):.0f} us",
             xy=(0, us(best[3])), xytext=(4, us(best[3])*2.2), fontsize=8,
             arrowprops=dict(arrowstyle="->", lw=0.7))
axL.annotate(f"{worst[0]}/{worst[1]}/{worst[2]}\n{us(worst[3]):.0f} us",
             xy=(len(y)-1, us(worst[3])), xytext=(len(y)-22, us(worst[3])*0.5), fontsize=8,
             arrowprops=dict(arrowstyle="->", lw=0.7))
fig.tight_layout()
fig.savefig(os.path.join(FIG, "fig_perf_panelB.pdf"))
fig.savefig(os.path.join(FIG, "fig_perf_panelB.png"), dpi=130)
print("wrote fig_perf_panelB.{pdf,png}")

# ---- 3D view -------------------------------------------------------------
fig3 = plt.figure(figsize=(8.5, 7))
ax = fig3.add_subplot(111, projection="3d")
xs = [idx[r[0]] for r in rows]
ys = [idx[r[1]] for r in rows]
zs = [idx[r[2]] for r in rows]
cs = [us(r[3]) for r in rows]
p = ax.scatter(xs, ys, zs, c=cs, cmap="viridis_r", s=90,
               norm=matplotlib.colors.LogNorm(vmin=min(cs), vmax=max(cs)),
               depthshade=True, edgecolors="0.3", linewidths=0.4)
ax.set_xticks(range(4)); ax.set_xticklabels(ORDER)
ax.set_yticks(range(4)); ax.set_yticklabels(ORDER)
ax.set_zticks(range(4)); ax.set_zticklabels(ORDER)
ax.set_xlabel("initiator"); ax.set_ylabel("controller"); ax.set_zlabel("device")
ax.set_title("In-proc federation cost (us/txn, log colour)\n"
             "axes ordered cheapest->dearest by controller cost")
cb = fig3.colorbar(p, ax=ax, shrink=0.6, pad=0.12)
cb.set_label("us per txn (log)")
ax.view_init(elev=22, azim=-58)
fig3.tight_layout()
fig3.savefig(os.path.join(FIG, "fig_perf_3d.pdf"))
fig3.savefig(os.path.join(FIG, "fig_perf_3d.png"), dpi=130)
print("wrote fig_perf_3d.{pdf,png}")

# ---- console summary -----------------------------------------------------
print("\n-- marginal mean us/txn by role (in-proc) --")
for role, nm in [(0, "initiator"), (1, "controller"), (2, "device")]:
    m = marginal(role)
    print(f"  {nm:10s}: " + "  ".join(f"{l}={us(m[l]):.0f}" for l in ORDER))
print(f"\n  best  {best[0]}/{best[1]}/{best[2]} = {us(best[3]):.1f} us")
print(f"  worst {worst[0]}/{worst[1]}/{worst[2]} = {us(worst[3]):.1f} us")
print(f"  spread = {worst[3]/best[3]:.1f}x")
