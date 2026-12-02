#!/usr/bin/env python3
"""
Plot Figs. 6, 9, 10, 12 and 13 of the CoFre paper from the CSV of parse_results.py.

Usage:
    ./plot_figures.py results.csv --figures 6 9 10 12 13 --output-dir figures

Each figure is written to <output-dir>/figN/: speedup, l1btb_mpki and
l2btb_mpki (PDF and PNG), its legends, and values.csv with the plotted numbers.
<output-dir>/figN.pdf has all the PDFs of the figure, one per page.
Fig. 10 is a single scatter plot (speedup versus storage overhead).

Speedup is the harmonic mean IPC of a policy over the harmonic mean IPC of LRU
with the same BTB geometry, minus one (in %). MPKI is weighted by the number of
simulated instructions of each trace.
"""

import argparse
import json
import subprocess
from decimal import Decimal, ROUND_DOWN
from pathlib import Path

import matplotlib
matplotlib.use("Agg")
import matplotlib.patches as mpatches
import matplotlib.pyplot as plt
import numpy as np
import pandas as pd
from matplotlib.ticker import FormatStrFormatter, MaxNLocator, MultipleLocator

import build_champsim as build  # configuration names and per-figure policies

STYLE = {
    "bars_figsize": (4, 2),
    "bar_width_fraction": 0.82,
    "bar_edge_linewidth": 0.5,
    "axis_label_fontsize": 16,
    "axis_tick_fontsize": 16,
    "legend_fontsize": 16,
    "legend_border_linewidth": 1.5,
    "grid_alpha": 0.25,
    "grid_linestyle": "--",
    "axes_edge_linewidth": 0.8,
    "output_dpi": 200,
    "scatter_figsize": (7, 5),
    "scatter_alpha": 0.9,
    "scatter_marker_size": 120,
}
COLORS = json.loads(Path(__file__).with_name("colors.json").read_text())
FIG12_GROUPS = ["C1", "C2", "C3", "C4", "C5"]
FIG12_SPEEDUP_CAP = 10  # Fig. 12 clips taller speedup bars and labels them
METRICS = [("speedup", "Speedup (%)"), ("l1btb_mpki", "MPKI"), ("l2btb_mpki", "MPKI")]

# Fig. 10: replacement metadata (KiB) of the 512x3 / 512x15 BTB, counting the
# hardware state, not the simulator data types.
EXTRA_WAY_KIB = 512 * 90 / (8 * 1024)  # one more L2 way: 512 entries of 90 bits
STORAGE_KIB = {
    'LRU': 4.125,
    'PLRU': 1.0,            # 512 x (2 + 14) tree bits
    'SRRIP': 2.250,
    'NRU': 1.125,
    'DRRIP': 2.250,
    'LFU-Shift': 4.500,     # 4-bit counters
    'LRU GHRP Bypass': 4.127 + 4.125,
    'CoFre': 0.375 + 6.750,  # aging counters and bypass filter + 6-bit counters
}
STORAGE_KIB_EXTRA_WAY = {'LRU': 4.375 + EXTRA_WAY_KIB, 'PLRU': 1.0625 + EXTRA_WAY_KIB}


def counter_storage_kib(policy, ht):
    """LFU-Shift / CoFre storage with (log2(HT + 1))-bit counters per entry."""
    kib = 512 * (3 + 15) * ht.bit_length() / (8 * 1024)
    return kib + (0.375 if policy.startswith("CoFre") else 0)


# ---------------------------------------------------------------- data

def load_csv(path):
    frame = pd.read_csv(path)
    frame.columns = frame.columns.str.strip()
    for column in ("instructions", "cycles", "ipc", "l1btb_mpki", "l2btb_mpki"):
        frame[column] = pd.to_numeric(frame[column], errors="raise")
    return frame


def harmonic_mean(values):
    return float(len(values) / np.sum(1.0 / values))


def summarize(frame, policy, geometry):
    """Aggregate the traces of one configuration into one row."""
    config = build.binary_name(policy, geometry)
    rows = frame.loc[frame.config_name.eq(config)]
    if rows.empty or rows.trace.duplicated().any():
        raise ValueError(f"Expected one row per trace for {config}")
    metrics = rows[["ipc", "l1btb_mpki", "l2btb_mpki"]]
    if not np.isfinite(metrics.to_numpy()).all() or metrics.lt(0).any().any() or not rows.ipc.gt(0).all():
        raise ValueError(f"Expected positive IPC and finite non-negative MPKI for {config}")
    weights = rows.instructions / rows.instructions.sum()
    return dict(policy=policy, config=config, n_traces=len(rows),
                ipc=harmonic_mean(rows.ipc),
                l1btb_mpki=float((rows.l1btb_mpki * weights).sum()),
                l2btb_mpki=float((rows.l2btb_mpki * weights).sum()),
                traces=frozenset(rows.trace))


def summarize_all(frame, selection):
    """Summarize (policy, geometry) pairs; all must cover the same traces."""
    values = pd.DataFrame([summarize(frame, policy, geometry) for policy, geometry in selection])
    if values.traces.nunique() != 1:
        raise ValueError("All configurations of a figure must have the same traces")
    return values.drop(columns="traces")


def round_speedup(value):
    """Round to tenths, rounding up only when the hundredths digit is above 5.

    Nonzero values that would round to zero are shown as +/-0.05 (Fig. 6).
    """
    number = Decimal(str(value))
    magnitude = abs(number)
    rounded = magnitude.quantize(Decimal("0.1"), rounding=ROUND_DOWN)
    if int((magnitude * 100).to_integral_value(rounding=ROUND_DOWN)) % 10 > 5:
        rounded += Decimal("0.1")
    if rounded == 0 and number != 0:
        rounded = Decimal("0.05")
    return float(-rounded if number < 0 else rounded)


# ---------------------------------------------------------------- drawing

def style_axis(axis):
    axis.grid(axis="y", alpha=STYLE["grid_alpha"], linestyle=STYLE["grid_linestyle"])
    axis.set_axisbelow(True)
    for spine in axis.spines.values():
        spine.set_visible(True)
        spine.set_color("black")
        spine.set_linewidth(STYLE["axes_edge_linewidth"])
    axis.tick_params(labelsize=STYLE["axis_tick_fontsize"])


def set_speedup_limits(axis, values):
    """Fit signed percentages with a small margin and draw the 0% line."""
    low, high = min(float(values.min()), 0), max(float(values.max()), 0)
    padding = max((high - low) * 0.08, 0.05)
    axis.set_ylim(low - padding, high + padding)
    axis.yaxis.set_major_locator(MaxNLocator(nbins=5, integer=high - low >= 1))
    axis.axhline(0, color="black", linewidth=1, zorder=4)


def set_mpki_limits(axis):
    """Start at zero and extend the top to the next major tick, keeping its label."""
    axis.set_ylim(bottom=0)
    lower, upper = axis.get_ylim()
    ticks = axis.yaxis.get_major_locator().tick_values(lower, upper)
    valid = ticks[np.isfinite(ticks) & (ticks >= lower) & (ticks >= upper - 1e-12)]
    top = float(valid[0]) if len(valid) else float(upper)
    visible = ticks[np.isfinite(ticks) & (ticks >= lower) & (ticks <= top)]
    if not np.isclose(visible, top).any():
        visible = np.append(visible, top)
    axis.set_ylim(top=top)
    axis.set_yticks(visible)


def format_y_ticks(axis):
    """Use the fewest decimals that represent every tick."""
    ticks = np.asarray(axis.get_yticks(), dtype=float)
    decimals = 0
    while decimals < 8 and not np.allclose(ticks * 10**decimals, np.round(ticks * 10**decimals), atol=1e-7):
        decimals += 1
    axis.yaxis.set_major_formatter(FormatStrFormatter(f"%.{decimals}f"))


def save_figure(figure, output_dir, stem):
    """Save PDF and PNG; legend-only figures are shrunk to the legend height."""
    if figure.legends:
        figure.canvas.draw()
        height = max(legend.get_window_extent().height / figure.dpi for legend in figure.legends) + 0.2
        figure.set_size_inches(figure.get_figwidth(), height)
    output_dir.mkdir(parents=True, exist_ok=True)
    for extension in ("pdf", "png"):
        output = output_dir / f"{stem}.{extension}"
        figure.savefig(output, dpi=STYLE["output_dpi"], bbox_inches="tight")
        if extension == "pdf":
            # pdfcrop writes temporary files to the current directory, which may be read-only in the container.
            subprocess.run(["pdfcrop", output.name, output.name], cwd=output_dir, check=True, capture_output=True)
    plt.close(figure)


def merge_pdfs(figure_dir):
    """Write the PDFs of one figure to <figure_dir>.pdf: legends first, then the plots."""
    plots = [figure_dir / f"{stem}.pdf" for stem in ("speedup", "scatter", "l1btb_mpki", "l2btb_mpki")]
    pdfs = sorted(figure_dir.glob("legend*.pdf")) + [pdf for pdf in plots if pdf.exists()]
    subprocess.run(["gs", "-q", "-dBATCH", "-dNOPAUSE", "-dSAFER", "-dAutoRotatePages=/None",
                    "-sDEVICE=pdfwrite", f"-sOutputFile={figure_dir}.pdf", *map(str, pdfs)], check=True)


def color_of(policy):
    return COLORS["LRU" if policy == "LRU GHRP Bypass" else policy]


def draw_bars(values, output_dir, x, width, speedup_column="speedup_percent",
              speedup_limits=set_speedup_limits, xticks=None):
    """Draw the speedup, L1 MPKI and L2 MPKI bar charts of one figure.

    speedup_limits(axis, values) sets the Y axis of the speedup chart.
    """
    columns = {"speedup": speedup_column, "l1btb_mpki": "l1btb_mpki", "l2btb_mpki": "l2btb_mpki"}
    for stem, ylabel in METRICS:
        column = columns[stem]
        figure, axis = plt.subplots(figsize=STYLE["bars_figsize"])
        for position, row in zip(x, values.itertuples()):
            palette = color_of(row.policy)
            axis.bar(position, getattr(row, column), width=width,
                     color=palette["color"], edgecolor=palette["edgecolor"],
                     hatch="///" if row.policy == "LRU GHRP Bypass" else "",
                     linewidth=STYLE["bar_edge_linewidth"], zorder=3)
        axis.set_ylabel(ylabel, fontsize=STYLE["axis_label_fontsize"])
        if xticks:
            axis.set_xticks(range(len(xticks)), xticks)
        else:
            axis.set_xticks([])
        style_axis(axis)
        if stem == "speedup":
            speedup_limits(axis, values[column])
        else:
            set_mpki_limits(axis)
        format_y_ticks(axis)
        figure.tight_layout()
        save_figure(figure, output_dir, stem)


def save_legend(output_dir, stem, labels, figsize):
    handles = [mpatches.Patch(facecolor=color_of(label)["color"],
                              edgecolor=color_of(label)["edgecolor"], label=label)
               for label in labels]
    save_handles_legend(output_dir, stem, handles, figsize)


def save_ghrp_legend(output_dir):
    handle = mpatches.Patch(facecolor="white", edgecolor="black", hatch="///", label="GHRP Bypass")
    save_handles_legend(output_dir, "legend_ghrp", [handle], (4, 0.8))


def save_handles_legend(output_dir, stem, handles, figsize):
    figure = plt.figure(figsize=figsize)
    legend = figure.legend(handles=handles, loc="center", ncol=len(handles),
                           fontsize=STYLE["legend_fontsize"], frameon=True)
    legend.get_frame().set_edgecolor("black")
    legend.get_frame().set_linewidth(STYLE["legend_border_linewidth"])
    legend.get_frame().set_facecolor("white")
    legend.get_frame().set_alpha(1)
    save_figure(figure, output_dir, stem)


def speedup_over_lru(values, lru_ipc):
    return (values.ipc / lru_ipc - 1) * 100


# ---------------------------------------------------------------- figures

def fig6(frame, output_dir):
    """Comparison with other replacement policies (512x3 / 512x15).

    Baselines insert into the L1 BTB; CoFre inserts into the L2 BTB.
    Speedup bars are rounded with round_speedup.
    """
    values = summarize_all(frame, [(p, build.BASE_GEOMETRY) for p in build.FIG6_POLICIES])
    values["speedup_percent"] = speedup_over_lru(values, values.ipc.iloc[0])
    values["speedup_plot"] = values.speedup_percent.map(round_speedup)
    draw_bars(values, output_dir, range(len(values)), STYLE["bar_width_fraction"],
              speedup_column="speedup_plot")
    save_legend(output_dir, "legend_policies",
                [p for p in build.FIG6_POLICIES if p != "LRU GHRP Bypass"], (8, 1.4))
    save_ghrp_legend(output_dir)
    return values


def fig9(frame, output_dir):
    """CoFre ablation (512x3 / 512x15)."""
    policies = ["LRU", "LFU-Shift", "CoFre_Coor", "CoFre_AB", "CoFre"]
    values = summarize_all(frame, [(p, build.BASE_GEOMETRY) for p in policies])
    values["speedup_percent"] = speedup_over_lru(values, values.ipc.iloc[0])
    draw_bars(values, output_dir, range(len(values)), STYLE["bar_width_fraction"])
    save_legend(output_dir, "legend_policies", policies, (8, 1.4))
    return values


def fig10(frame, output_dir):
    """Speedup over LRU versus storage overhead (512x3 / 512x15).

    Squares: LRU and PLRU with a 16-way L2 BTB, and CoFre counter widths.
    Unlabelled circles in the LFU-Shift color: LFU-Shift counter widths.
    """
    values = summarize_all(frame, build.fig10_configs())
    extra_way = values.config.str.contains("_L2BTB_512_16_", regex=False)
    variant = values.policy.isin(build.FIG10_VARIANTS)
    values["label"] = np.where(extra_way, values.policy + " +1way", values.policy)
    values.loc[variant, "label"] = np.where(values.policy[variant].str.startswith("CoFre"),
                                            "CoFre variants", "LFU-Shift variants")
    values["storage_kib"] = [
        STORAGE_KIB_EXTRA_WAY[row.policy] if is_extra else
        counter_storage_kib(row.policy, build.POLICIES[row.policy]["hotloop_th"]) if is_variant else
        STORAGE_KIB[row.policy]
        for row, is_extra, is_variant in zip(values.itertuples(), extra_way, variant)]
    values["speedup_percent"] = speedup_over_lru(values, values.ipc.iloc[0])

    figure, axis = plt.subplots(figsize=STYLE["scatter_figsize"])
    for row in values.itertuples():
        palette = COLORS[row.policy.split(" ")[0] if row.policy != "LRU GHRP Bypass" else "LRU"]
        if row.label in ("CoFre variants", "LRU +1way", "PLRU +1way"):
            marker = "s"
        elif row.policy == "CoFre":
            marker = "*"
        elif row.policy == "LRU GHRP Bypass":
            marker = "^"
        else:
            marker = "o"
        axis.scatter(row.storage_kib, row.speedup_percent, color=palette["color"], edgecolor="black",
                     marker=marker, s=STYLE["scatter_marker_size"] * (5 / 3 if marker == "*" else 1),
                     alpha=STYLE["scatter_alpha"], zorder=3, label=row.label)
    axis.set_xlabel("Storage Overhead (KB)", fontsize=STYLE["axis_label_fontsize"])
    axis.set_ylabel("Speedup over LRU (%)", fontsize=STYLE["axis_label_fontsize"])
    style_axis(axis)
    axis.grid(axis="x", alpha=STYLE["grid_alpha"], linestyle=STYLE["grid_linestyle"])
    set_speedup_limits(axis, values.speedup_percent)
    axis.yaxis.set_major_locator(MultipleLocator(1))
    format_y_ticks(axis)
    handles, labels = axis.get_legend_handles_labels()
    entries = dict(zip(labels, handles))
    entries.pop("LFU-Shift variants")  # same color as LFU-Shift
    figure.tight_layout()
    save_figure(figure, output_dir, "scatter")

    figure = plt.figure(figsize=(4, len(entries) * STYLE["legend_fontsize"] / 72 * 1.5 + 0.4))
    legend = figure.legend(handles=list(entries.values()), labels=list(entries), loc="center",
                           ncol=1, fontsize=STYLE["legend_fontsize"], frameon=True)
    legend.get_frame().set_edgecolor("black")
    legend.get_frame().set_linewidth(STYLE["legend_border_linewidth"])
    save_figure(figure, output_dir, "legend_scatter")
    return values


def fig12(frame, output_dir):
    """Fig. 6 policies on the BTB configurations C1-C5 of Table II."""
    policies = build.FIG6_POLICIES
    selection = [(p, g) for g in build.FIG12_GEOMETRIES for p in policies]
    values = summarize_all(frame, selection)
    values.insert(0, "group", [g for g in FIG12_GROUPS for _ in policies])
    lru_ipc = values.loc[values.policy.eq("LRU")].set_index("group").ipc
    values["speedup_percent"] = (values.ipc / values.group.map(lru_ipc) - 1) * 100

    width = STYLE["bar_width_fraction"] / len(policies)
    x = [FIG12_GROUPS.index(row.group) + (policies.index(row.policy) - (len(policies) - 1) / 2) * width
         for row in values.itertuples()]

    def speedup_limits(axis, speedups):
        set_speedup_limits(axis, speedups.clip(upper=FIG12_SPEEDUP_CAP))
        axis.set_ylim(top=FIG12_SPEEDUP_CAP)
        axis.set_yticks([-5, 0, 5, 10])
        for position, speedup in zip(x, speedups):
            if speedup > FIG12_SPEEDUP_CAP:
                axis.text(position, FIG12_SPEEDUP_CAP, f"{speedup:.1f}", ha="center", va="bottom",
                          fontsize=STYLE["axis_tick_fontsize"], fontweight="bold", clip_on=False)

    draw_bars(values, output_dir, x, width, speedup_limits=speedup_limits, xticks=FIG12_GROUPS)
    save_legend(output_dir, "legend_policies",
                [p for p in policies if p != "LRU GHRP Bypass"], (8, 1.4))
    save_ghrp_legend(output_dir)
    return values


def fig13(frame, output_dir):
    """Comparison with Thermometer (512x3 / 512x15)."""
    policies = ["LRU"] + build.FIG13_POLICIES + ["CoFre"]
    values = summarize_all(frame, [(p, build.BASE_GEOMETRY) for p in policies])
    values["speedup_percent"] = speedup_over_lru(values, values.ipc.iloc[0])
    def speedup_limits(axis, speedups):
        set_speedup_limits(axis, speedups)
        axis.set_ylim(bottom=0)

    draw_bars(values, output_dir, range(len(values)), STYLE["bar_width_fraction"],
              speedup_limits=speedup_limits)
    save_legend(output_dir, "legend_policies", policies, (8, 1.4))
    return values


FIGURES = {"6": fig6, "9": fig9, "10": fig10, "12": fig12, "13": fig13}


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("csv", type=Path, help="CSV written by parse_results.py")
    parser.add_argument("--figures", nargs="+", choices=FIGURES, default=list(FIGURES))
    parser.add_argument("--output-dir", type=Path, default=Path("figures"))
    args = parser.parse_args()

    frame = load_csv(args.csv)
    for figure in args.figures:
        output_dir = args.output_dir / f"fig{figure}"
        values = FIGURES[figure](frame, output_dir)
        values.to_csv(output_dir / "values.csv", index=False, float_format="%.17g")
        merge_pdfs(output_dir)
        print(f"Fig. {figure}: {len(values)} configurations, "
              f"{values.n_traces.iloc[0]} traces -> {output_dir}")


if __name__ == "__main__":
    main()
