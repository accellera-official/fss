#!/usr/bin/env python3
"""Render the FULL 576-point language x transport x speed surface.

Input : docs/papers/data/sweep_576.csv  (9 hop-pairs x 64 language triples)
Output:
  fig_perf_576_grid.{pdf,png}   : 3x3 facet grid (hop1 x hop2); each panel = its
                                  64 triples ranked best->worst, colour = controller.
                                  Every one of the 576 points is drawn, none occluded.
  fig_perf_576_strip.{pdf,png}  : all 576 on ONE axis, sorted best->worst, colour =
                                  hop-pair class (in-proc / one-cross / two-cross) —
                                  the single-glance "what dominates" view.

Federation per-frame wall time at the SINK: time-sync-bound → an ORDERING/envelope.
Absolute us carry run-to-run noise; the SHAPE (transport tiers, controller ranking,
spread-compression) is the result.
"""
import csv, os, math
import numpy as np
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.patches import Patch

HERE = os.path.dirname(os.path.abspath(__file__))
FIG  = os.path.join(HERE, "..", "figures")
os.makedirs(FIG, exist_ok=True)
us = lambda ns: ns / 1000.0
def canon(l): return "sc" if l == "systemc" else l

rows = []
with open(os.path.join(HERE, "sweep_576.csv")) as f:
    for r in csv.DictReader(f):
        if r["ok"] != "1" or r["ns_per_txn"] in ("NA", ""):
            continue
        rows.append((r["hop1"], r["hop2"], canon(r["init"]), canon(r["ctrl"]),
                     canon(r["dev"]), us(float(r["ns_per_txn"]))))

KINDS = ["inproc", "shm", "zenoh"]
CTRLCLR = {"sc": "#c44e52", "rust": "#55a868", "fmi": "#4c72b0", "python": "#8172b3"}

# global y-range so all panels share a scale
allv = [t[5] for t in rows]
ymin, ymax = min(allv) * 0.8, max(allv) * 1.25

# ---- 3x3 facet grid: hop1 (rows) x hop2 (cols) ---------------------------
fig, axs = plt.subplots(3, 3, figsize=(11, 9), sharex=True, sharey=True)
for i, k1 in enumerate(KINDS):
    for j, k2 in enumerate(KINDS):
        ax = axs[i][j]
        cell = sorted([t for t in rows if t[0] == k1 and t[1] == k2], key=lambda t: t[5])
        if cell:
            y = [t[5] for t in cell]
            ax.bar(range(len(y)), y, color=[CTRLCLR[t[3]] for t in cell], width=1.0)
            ax.text(0.04, 0.90, f"n={len(y)}  med={np.median(y):.0f}us",
                    transform=ax.transAxes, fontsize=7, va="top")
        ax.set_yscale("log"); ax.set_ylim(ymin, ymax)
        if i == 0: ax.set_title(f"hop2 = {k2}", fontsize=9)
        if j == 0: ax.set_ylabel(f"hop1 = {k1}\nus/txn (log)", fontsize=8)
fig.suptitle("Full 576: federation cost, hop1 x hop2 x (64 language triples, "
             "ranked best->worst; colour = controller)", fontsize=11)
fig.legend(handles=[Patch(color=CTRLCLR[l], label=f"{l} ctrl") for l in ["rust", "fmi", "sc", "python"]],
           loc="lower center", ncol=4, fontsize=8, bbox_to_anchor=(0.5, -0.01))
fig.tight_layout(rect=(0, 0.03, 1, 0.97))
fig.savefig(os.path.join(FIG, "fig_perf_576_grid.pdf"))
fig.savefig(os.path.join(FIG, "fig_perf_576_grid.png"), dpi=130)
print("wrote fig_perf_576_grid.{pdf,png}")

# ---- all 576 on one axis, ranked, colour = boundary count ----------------
def crossings(k1, k2):
    return sum(1 for k in (k1, k2) if k != "inproc")
CROSSCLR = {0: "#55a868", 1: "#4c72b0", 2: "#c44e52"}
CROSSLBL = {0: "in-proc (0 boundaries)", 1: "1 process boundary", 2: "2 process boundaries"}
srt = sorted(rows, key=lambda t: t[5])
fig2, ax = plt.subplots(1, 1, figsize=(11, 4.2))
y = [t[5] for t in srt]
cols = [CROSSCLR[crossings(t[0], t[1])] for t in srt]
ax.bar(range(len(y)), y, color=cols, width=1.0)
ax.set_yscale("log")
ax.set_ylabel("us per txn (log) - federation @ sink")
ax.set_xlabel(f"all {len(y)} (transport-pair x language-triple) configs, sorted best -> worst")
ax.set_title("Full surface: every measured config ranked (colour = process boundaries crossed)")
ax.legend(handles=[Patch(color=CROSSCLR[c], label=CROSSLBL[c]) for c in (0, 1, 2)],
          fontsize=8, loc="upper left")
fig2.tight_layout()
fig2.savefig(os.path.join(FIG, "fig_perf_576_strip.pdf"))
fig2.savefig(os.path.join(FIG, "fig_perf_576_strip.png"), dpi=130)
print("wrote fig_perf_576_strip.{pdf,png}")

# ---- console summary -----------------------------------------------------
print(f"\ntotal delivering configs: {len(rows)}/576")
print("\n-- median us/txn by hop-pair --")
for k1 in KINDS:
    for k2 in KINDS:
        v = [t[5] for t in rows if t[0] == k1 and t[1] == k2]
        if v:
            print(f"  {k1:6s}/{k2:6s}: n={len(v):2d}  min={min(v):5.0f}  med={np.median(v):6.0f}  max={max(v):6.0f}")
print("\n-- median us/txn by #boundaries --")
for c in (0, 1, 2):
    v = [t[5] for t in rows if crossings(t[0], t[1]) == c]
    if v: print(f"  {c} boundary: n={len(v):3d}  med={np.median(v):6.0f}")
