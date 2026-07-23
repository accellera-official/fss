#!/usr/bin/env python3
"""Full 576 as a 3D SURFACE: language x transport x speed.

Input : docs/papers/data/sweep_576.csv
Output: fig_perf_576_surface.{pdf,png}

Grid  : X = 9 transport hop-pairs (ordered cheapest->dearest by median),
        Y = 64 language triples   (ordered fast->slow by IN-PROCESS cost, the one
                                   regime where language differentiates ~16x),
        Z = us/txn (federation @ sink, log10).  Every one of the 576 cells is a
        vertex; any non-delivering cell is a gap (NaN) so the sheet is honest
        (the current orchestrator sweep delivers all 576).

The sheet rises with BOTH axes: transport boundaries (X) lift the whole ridge,
language choice (Y) tilts each transport's profile — and the Y-tilt flattens as X
moves to the cross-process end.  Time-sync-bound => an ordering/envelope, not a
transport micro-benchmark; absolute us carry run-to-run noise, the SHAPE is the
result.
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
def canon(l): return "sc" if l == "systemc" else l

cell = {}   # (hop1,hop2,init,ctrl,dev) -> us/txn
with open(os.path.join(HERE, "sweep_576.csv")) as f:
    for r in csv.DictReader(f):
        if r["ok"] != "1" or r["ns_per_txn"] in ("NA", ""):
            continue
        cell[(r["hop1"], r["hop2"], canon(r["init"]), canon(r["ctrl"]), canon(r["dev"]))] \
            = us(float(r["ns_per_txn"]))

KINDS = ["inproc", "shm", "zenoh"]
LANGS = ["systemc", "rust", "fmi", "python"]
HOPS = [(a, b) for a in KINDS for b in KINDS]
TRIPLES = [(canon(i), canon(c), canon(d)) for i in LANGS for c in LANGS for d in LANGS]

# build Z[y_triple, x_hop] in us
Z = np.full((len(TRIPLES), len(HOPS)), np.nan)
for yi, (i, c, d) in enumerate(TRIPLES):
    for xi, (h1, h2) in enumerate(HOPS):
        v = cell.get((h1, h2, i, c, d))
        if v is not None:
            Z[yi, xi] = v

# order X by median cost (cheapest -> dearest).  Order Y by the inproc/inproc
# cost — the ONE regime where language actually differentiates (~16x); ordering
# by the mean-over-transports instead scatters that signal (the other 8 hop-pairs
# are cross-process, where the ~1.2ms time-sync floor flattens language to ~1.5x,
# so a mean-ordered Y is near-constant and the near edge looks like noise).
xorder = sorted(range(len(HOPS)), key=lambda xi: np.nanmedian(Z[:, xi]))
_ii = HOPS.index(("inproc", "inproc"))
yorder = sorted(range(len(TRIPLES)), key=lambda yi: Z[yi, _ii])
Z = Z[np.ix_(yorder, xorder)]
HOPS_S = [HOPS[xi] for xi in xorder]
TRIPLES_S = [TRIPLES[yi] for yi in yorder]
Zlog = np.log10(Z)

X, Y = np.meshgrid(np.arange(len(HOPS_S)), np.arange(len(TRIPLES_S)))

fig = plt.figure(figsize=(15, 11))
ax = fig.add_subplot(111, projection="3d")
# fill any gaps by nearest-in-row so the sheet is continuous (gaps still shown
# honestly in the heatmap companion); a continuous sheet reads the shape far better.
# With the current orchestrator sweep there are no gaps, so this is a no-op.
Zfill = Zlog.copy()
for yi in range(Zfill.shape[0]):
    row = Zfill[yi]
    if np.all(np.isnan(row)):
        continue
    idx = np.arange(len(row))
    good = ~np.isnan(row)
    row[~good] = np.interp(idx[~good], idx[good], row[good])
surf = ax.plot_surface(X, Y, Zfill, cmap="viridis_r", rstride=1, cstride=1,
                       linewidth=0, edgecolor="none", antialiased=True, alpha=0.97,
                       vmin=np.nanmin(Zlog), vmax=np.nanmax(Zlog))
ax.set_xticks(range(len(HOPS_S)))
ax.set_xticklabels([f"{a}/{b}".replace("inproc", "ip") for a, b in HOPS_S],
                   fontsize=9, rotation=25, ha="right")
ax.set_xlabel("\ntransport  hop1/hop2  (cheap -> dear)", fontsize=11, labelpad=22)
ax.set_ylabel("\nlanguage triple (by in-process cost, fast -> slow)", fontsize=11, labelpad=18)
# label a few Y ticks (init/ctrl/dev) so the axis is readable without clutter,
# always including the first (best) and last (worst) so both endpoints are named.
yt = sorted(set(list(range(0, len(TRIPLES_S), 8)) + [len(TRIPLES_S) - 1]))
ax.set_yticks(yt)
ax.set_yticklabels(["/".join(TRIPLES_S[t]) for t in yt], fontsize=7)
zt = [1, 2, 3]  # 10,100,1000 us
ax.set_zticks(zt); ax.set_zticklabels(["10", "100", "1000"], fontsize=9)
ax.set_zlabel("us / txn (log)", fontsize=11, labelpad=8)
ax.set_title("Federation cost surface: language x transport x speed (576 cells)\n"
             "each vertex = one (transport-pair, language-triple); height = us/txn",
             fontsize=12)
cb = fig.colorbar(surf, ax=ax, shrink=0.5, pad=0.09, ticks=[1, 2, 3])
cb.ax.set_yticklabels(["10", "100", "1000"]); cb.set_label("us/txn (log)")
ax.view_init(elev=30, azim=-110)
# tighten the 3D bounding cube (a wide/flat box wastes far less page than the
# default near-cube) and crop the figure margin on save — 3D axes otherwise leave
# a large whitespace border in the PDF.
ax.set_box_aspect((1.6, 1.15, 0.75))
fig.savefig(os.path.join(FIG, "fig_perf_576_surface.pdf"), bbox_inches="tight", pad_inches=0.02)
fig.savefig(os.path.join(FIG, "fig_perf_576_surface.png"), dpi=140, bbox_inches="tight", pad_inches=0.02)
print("wrote fig_perf_576_surface.{pdf,png}")

# a second, purely categorical heatmap companion (no interpolation illusion)
fig2, ax2 = plt.subplots(figsize=(7.5, 10))
im = ax2.imshow(Zlog, aspect="auto", cmap="viridis_r", origin="lower")
ax2.set_xticks(range(len(HOPS_S)))
ax2.set_xticklabels([f"{a}/{b}".replace("inproc", "ip") for a, b in HOPS_S],
                    rotation=40, ha="right", fontsize=7)
ax2.set_yticks(range(0, len(TRIPLES_S), 4))
ax2.set_yticklabels(["/".join(TRIPLES_S[t]) for t in range(0, len(TRIPLES_S), 4)], fontsize=5)
ax2.set_xlabel("transport hop1/hop2 (cheap -> dear)")
ax2.set_ylabel("language triple init/ctrl/dev (best -> worst)")
ax2.set_title("Same surface as a heatmap (grey = non-delivering cell)")
ax2.set_facecolor("0.85")
cb2 = fig2.colorbar(im, ax=ax2, shrink=0.6, ticks=[1, 2, 3])
cb2.ax.set_yticklabels(["10", "100", "1000"]); cb2.set_label("us/txn (log)")
fig2.tight_layout()
fig2.savefig(os.path.join(FIG, "fig_perf_576_heatmap.pdf"), bbox_inches="tight", pad_inches=0.02)
fig2.savefig(os.path.join(FIG, "fig_perf_576_heatmap.png"), dpi=140, bbox_inches="tight", pad_inches=0.02)
print("wrote fig_perf_576_heatmap.{pdf,png}")

print(f"\ndelivering {np.sum(~np.isnan(Z))}/576 vertices")
print("transport medians (sorted):")
for xi, (a, b) in enumerate(HOPS_S):
    print(f"  {a:6s}/{b:6s}  median={np.nanmedian(Z[:, xi]):6.0f} us")
