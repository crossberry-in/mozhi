#!/usr/bin/env python3
"""Data extraction and chart generation for the Mozhi 3.20 release report.

Reads the verified benchmark JSONs under benchmarks/results/native-evolution-*
and produces matplotlib charts following typesetting/charts.md rules.
Every number in the report comes from these files at generation time.
"""
import json
import os
from pathlib import Path

import matplotlib
matplotlib.use("Agg")
import matplotlib.font_manager as fm
import matplotlib.pyplot as plt

REPO = Path(__file__).resolve().parents[2]
RESULTS = REPO / "benchmarks" / "results"
OUTDIR = Path(__file__).resolve().parent / "charts"
OUTDIR.mkdir(exist_ok=True)

# Fonts: English report; Noto Sans SC covers any CJK that might slip in,
# DejaVu Sans catches symbols.
for fp in ("/usr/share/fonts/truetype/chinese/NotoSansSC-Regular.ttf",
           "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"):
    if os.path.exists(fp):
        fm.fontManager.addfont(fp)
plt.rcParams["font.sans-serif"] = ["DejaVu Sans", "Noto Sans SC"]
plt.rcParams["axes.unicode_minus"] = False

# Cascade palette (design_engine palette-cascade --intent cold --mode minimal --seed 320)
ACCENT = "#246a8d"
ACCENT_2 = "#c65a6c"
HEADER_FILL = "#435660"
ICON = "#3d6f88"
BORDER = "#bccdd5"
TEXT_MUTED = "#767c7f"
TEXT_PRIMARY = "#1a1c1d"

NATIVE_LEVELS = ("native-O0", "native-O1", "native-O2", "native-O3")


def load(label):
    path = RESULTS / f"native-evolution-{label}" / "report.json"
    with open(path) as f:
        return json.load(f)


def case(data, wl, n):
    return data["cases"].get(f"{wl}-{n}", {})


def med(data, wl, n, eng):
    e = case(data, wl, n).get(eng)
    return e.get("median") if e else None


def spills(data, wl, n, eng):
    e = case(data, wl, n).get(eng)
    return e.get("spills") if e else None


def rss_kb(data, wl, n, eng):
    e = case(data, wl, n).get(eng)
    if e:
        return e.get("rss_kb")
    return None


def cpu_pct(data, wl, n, eng):
    e = case(data, wl, n).get(eng)
    if e:
        return e.get("cpu_pct")
    return None


def _style_ax(ax):
    ax.spines["top"].set_visible(False)
    ax.spines["right"].set_visible(False)
    ax.spines["left"].set_color(BORDER)
    ax.spines["bottom"].set_color(BORDER)
    ax.tick_params(colors=TEXT_MUTED, labelsize=10)
    ax.grid(True, axis="y", linestyle="--", alpha=0.2, linewidth=0.5)
    ax.set_axisbelow(True)


def chart_speedup(baseline, final):
    """Speedup baseline-O3 -> final-O3 per workload (10M and 100M)."""
    rows = []
    for wl in ("arithmetic", "lcg", "calls"):
        for n in (10_000_000, 100_000_000):
            b = med(baseline, wl, n, "native-O3")
            f = med(final, wl, n, "native-O3")
            if b and f:
                rows.append((wl, n, b / f))
    rows.sort(key=lambda r: (r[0], r[1]))
    labels = [f"{wl}\n{int(n/1e6)}M" for wl, n, _ in rows]
    vals = [s for _, _, s in rows]
    fig, ax = plt.subplots(figsize=(7.0, 3.4), dpi=200)
    bars = ax.bar(labels, vals, width=0.58, color=ACCENT, edgecolor="none")
    for bar, v in zip(bars, vals):
        ax.text(bar.get_x() + bar.get_width() / 2, v + 0.05, f"{v:.2f}x",
                ha="center", va="bottom", fontsize=10, color=TEXT_PRIMARY)
    ax.axhline(1.0, color=ACCENT_2, linewidth=1.2, linestyle="--", alpha=0.8)
    ax.text(len(rows) - 0.45, 1.06, "1.0x baseline", fontsize=9, color=ACCENT_2,
            ha="right")
    ax.set_ylabel("Speedup (O3 vs O3)", fontsize=10, color=TEXT_PRIMARY)
    ax.set_ylim(0, max(vals) * 1.25)
    _style_ax(ax)
    ax.grid(axis="x", visible=False)
    fig.tight_layout(pad=1.5)
    path = OUTDIR / "chart_speedup.png"
    fig.savefig(path, facecolor="white")
    plt.close(fig)
    return rows


def chart_levels(final):
    """Engine medians at 10M for arithmetic and lcg, log scale."""
    engines = ["interp", "vm", "native-O0", "native-O1", "native-O2",
               "native-O3", "c"]
    labels = ["interp", "VM (MZX)", "native O0", "native O1", "native O2",
              "native O3", "C -O2"]
    colors = [ICON, ICON, ACCENT, ACCENT, ACCENT, ACCENT, TEXT_MUTED]
    fig, axes = plt.subplots(1, 2, figsize=(8.6, 3.5), dpi=200)
    for ax, wl in zip(axes, ("arithmetic", "lcg")):
        vals = []
        for eng in engines:
            m = med(final, wl, 10_000_000, eng)
            vals.append(m * 1000 if m else 0)
        bars = ax.bar(labels, vals, width=0.6,
                      color=colors, edgecolor="none")
        ax.set_yscale("log")
        ax.set_ylim(top=max(vals) * 12)
        ax.set_title(wl, fontsize=11, color=TEXT_PRIMARY, loc="left")
        ax.set_ylabel("median ms (log)", fontsize=9, color=TEXT_PRIMARY)
        _style_ax(ax)
        ax.grid(axis="x", visible=False)
        for bar, v in zip(bars, vals):
            if v > 0:
                ax.text(bar.get_x() + bar.get_width() / 2,
                        v * 1.25, f"{v:.0f}" if v >= 10 else f"{v:.1f}",
                        ha="center", va="bottom", fontsize=8, color=TEXT_PRIMARY)
        ax.tick_params(axis="x", labelsize=8, rotation=30)
    handles = [plt.Rectangle((0, 0), 1, 1, facecolor=ICON),
               plt.Rectangle((0, 0), 1, 1, facecolor=ACCENT),
               plt.Rectangle((0, 0), 1, 1, facecolor=TEXT_MUTED)]
    fig.legend(handles, ["reference engines", "native backend", "C -O2"],
               loc="upper center", bbox_to_anchor=(0.5, 1.06), ncol=3,
               frameon=False, fontsize=10)
    fig.tight_layout(pad=1.8)
    path = OUTDIR / "chart_levels.png"
    fig.savefig(path, facecolor="white", bbox_inches="tight")
    plt.close(fig)
    return path


def chart_spills(baseline, final):
    """Spill slots O0 vs O3, baseline vs final, per workload at 100M."""
    workloads = ["arithmetic", "lcg", "calls"]
    series = []
    for wl in workloads:
        b0 = spills(baseline, wl, 100_000_000, "native-O0")
        b3 = spills(baseline, wl, 100_000_000, "native-O3")
        f0 = spills(final, wl, 100_000_000, "native-O0")
        f3 = spills(final, wl, 100_000_000, "native-O3")
        series.append((wl, b0, b3, f0, f3))
    fig, ax = plt.subplots(figsize=(7.0, 3.4), dpi=200)
    xs = range(len(workloads))
    w = 0.19
    bars1 = ax.bar([x - 1.5 * w for x in xs], [s[1] for s in series], w,
                   label="baseline O0", color=BORDER, edgecolor="none")
    bars2 = ax.bar([x - 0.5 * w for x in xs], [s[2] for s in series], w,
                   label="baseline O3", color=TEXT_MUTED, edgecolor="none")
    bars3 = ax.bar([x + 0.5 * w for x in xs], [s[3] for s in series], w,
                   label="final O0", color=ICON, edgecolor="none")
    bars4 = ax.bar([x + 1.5 * w for x in xs], [s[4] for s in series], w,
                   label="final O3", color=ACCENT, edgecolor="none")
    for bars in (bars1, bars2, bars3, bars4):
        for bar in bars:
            ax.text(bar.get_x() + bar.get_width() / 2, bar.get_height() + 0.3,
                    f"{int(bar.get_height())}", ha="center", va="bottom",
                    fontsize=8.5, color=TEXT_PRIMARY)
    ax.set_xticks(list(xs))
    ax.set_xticklabels(workloads, fontsize=10)
    ax.set_ylabel("spill slots", fontsize=10, color=TEXT_PRIMARY)
    ax.set_ylim(0, max(max(s[1:]) for s in series) * 1.3)
    ax.legend(loc="upper left", bbox_to_anchor=(0.0, 1.16), ncol=4,
              frameon=False, fontsize=9)
    _style_ax(ax)
    ax.grid(axis="x", visible=False)
    fig.tight_layout(pad=1.8)
    path = OUTDIR / "chart_spills.png"
    fig.savefig(path, facecolor="white")
    plt.close(fig)
    return series


def chart_extended(final):
    """Extended workloads (arrays, allocation): interp vs VM vs C at 10M."""
    engines = ["interp", "vm", "c"]
    labels = ["interpreter", "VM (MZX)", "C -O2"]
    fig, axes = plt.subplots(1, 2, figsize=(8.6, 3.4), dpi=200)
    for ax, wl in zip(axes, ("arrays", "allocation")):
        vals = []
        for eng in engines:
            m = med(final, wl, 10_000_000, eng)
            vals.append(m * 1000 if m else 0)
        colors = [ICON, ICON, TEXT_MUTED]
        bars = ax.bar(labels, vals, width=0.5, color=colors, edgecolor="none")
        ax.set_title(wl, fontsize=11, color=TEXT_PRIMARY, loc="left")
        ax.set_ylabel("median ms", fontsize=9, color=TEXT_PRIMARY)
        ax.set_ylim(top=max(vals) * 1.3)
        _style_ax(ax)
        ax.grid(axis="x", visible=False)
        for bar, v in zip(bars, vals):
            if v > 0:
                ax.text(bar.get_x() + bar.get_width() / 2, v * 1.03,
                        f"{v:.0f}", ha="center", va="bottom", fontsize=9,
                        color=TEXT_PRIMARY)
        ax.tick_params(axis="x", labelsize=9)
    fig.tight_layout(pad=1.8)
    path = OUTDIR / "chart_extended.png"
    fig.savefig(path, facecolor="white")
    plt.close(fig)
    return path


def generate_all():
    baseline = load("baseline")
    final = load("final-ext")
    out = {}
    out["speedup_rows"] = chart_speedup(baseline, final)
    out["speedup_path"] = OUTDIR / "chart_speedup.png"
    out["levels_path"] = chart_levels(final)
    out["spill_series"] = chart_spills(baseline, final)
    out["spills_path"] = OUTDIR / "chart_spills.png"
    out["extended_path"] = chart_extended(final)
    return out


if __name__ == "__main__":
    print(json.dumps(generate_all(), indent=1, default=str))
