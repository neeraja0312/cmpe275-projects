#!/usr/bin/env python3
"""Statistics and figures from the raw benchmark CSVs only (W7). Usage: plot.py <results dir>

Writes <dir>/summary.csv (no third-party code needed) and, if matplotlib is installed, <dir>/fig-*.png.
A measurement tool, not part of the library. Results with different transport or scope are never merged:
those two columns are part of every group and every label.
"""
import csv
import math
import statistics
import sys
from collections import defaultdict
from pathlib import Path

KEY = ("experiment", "operation", "transport", "scope", "size_bytes", "npes", "hosts", "ops_per_sample", "unit")
# Two-sided 95 % Student t quantiles by degrees of freedom (standard table); 1.96 above 120.
T95 = [(1, 12.706), (2, 4.303), (3, 3.182), (4, 2.776), (5, 2.571), (7, 2.365), (10, 2.228), (15, 2.131),
       (20, 2.086), (30, 2.042), (40, 2.021), (49, 2.010), (60, 2.000), (120, 1.980)]


def t95(df):
    # For a df between table rows use the row below it, which gives a slightly wider interval.
    return 1.96 if df > 120 else [t for d, t in T95 if d <= df][-1]


def percentile(sorted_values, p):
    i = (len(sorted_values) - 1) * p
    lo, hi = math.floor(i), math.ceil(i)
    return sorted_values[lo] + (sorted_values[hi] - sorted_values[lo]) * (i - lo)


def summarize(folder):
    groups = defaultdict(list)
    for path in sorted(folder.glob("*.csv")):
        with path.open(newline="") as f:
            reader = csv.DictReader(f)
            if reader.fieldnames is None or "experiment" not in reader.fieldnames:
                continue  # summary.csv has the same key columns, footprint.csv does not
            if "trial" not in reader.fieldnames:
                continue
            for row in reader:
                groups[tuple(row[k] for k in KEY)].append(float(row["value"]))
    rows = []
    for key, values in groups.items():
        v = sorted(values)
        n = len(v)
        mean = statistics.fmean(v)
        sd = statistics.stdev(v) if n > 1 else 0.0
        half = t95(n - 1) * sd / math.sqrt(n) if n > 1 else 0.0
        row = dict(zip(KEY, key))
        row.update(samples=n, median=percentile(v, 0.5), p95=percentile(v, 0.95), p99=percentile(v, 0.99),
                   mean=mean, sd=sd, ci95_low=mean - half, ci95_high=mean + half)
        rows.append(row)
    rows.sort(key=lambda r: (r["experiment"], r["operation"], r["transport"], int(r["npes"]), int(r["size_bytes"])))
    if not rows:
        sys.exit(f"no benchmark CSVs in {folder}")
    with (folder / "summary.csv").open("w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=list(rows[0]))
        w.writeheader()
        w.writerows({k: f"{x:.3f}" if isinstance(x, float) else x for k, x in r.items()} for r in rows)
    return rows


def figure(plt, folder, name, title, series, xlabel, ylabel, logx=True, logy=True):
    """series: {label: [(x, median, p95)]}; the shaded band goes from the median to p95."""
    if not series:
        return
    fig, ax = plt.subplots(figsize=(7, 4.3))
    for label, points in sorted(series.items()):
        x, med, hi = zip(*sorted(points))
        line, = ax.plot(x, med, marker="o", markersize=4, label=label)
        ax.fill_between(x, med, hi, color=line.get_color(), alpha=0.15)
    if logx:
        ax.set_xscale("log", base=2)
    if logy:
        ax.set_yscale("log")
    ax.set_title(title, fontsize=10)
    ax.set_xlabel(xlabel)
    ax.set_ylabel(ylabel)
    ax.grid(True, alpha=0.3)
    ax.legend(fontsize=8)
    fig.tight_layout()
    fig.savefig(folder / f"fig-{name}.png", dpi=150)
    plt.close(fig)


def plots(folder, rows):
    try:
        import matplotlib
        matplotlib.use("Agg")
        import matplotlib.pyplot as plt
    except ImportError:
        print("matplotlib not installed: wrote summary.csv only")
        return

    def series(exp, x, label, keep=lambda r: True):
        out = defaultdict(list)
        for r in rows:
            if r["experiment"] == exp and keep(r):
                out[label(r)].append((int(r[x]), r["median"], r["p95"]))
        return out

    def named(r):
        return f'{r["operation"]} ({r["transport"]}, {r["scope"]})'

    figure(plt, folder, "e1", "E1: put/get time by size (band: median to p95)",
           series("E1", "size_bytes", named), "bytes", "ns per operation")
    figure(plt, folder, "e10", "E10: sum a remote table, get then add vs ask the owner",
           series("E10", "size_bytes", named, lambda r: r["operation"].startswith("sum_")), "table bytes",
           "ns per operation")
    figure(plt, folder, "e2", "E2: non-blocking put, 4 KiB, by quiet interval",
           _depth(rows), "puts between quiets", "ns per put", logy=False)
    figure(plt, folder, "e4", "E4: barrier_all by number of PEs",
           series("E4", "npes", named), "PEs", "ns per barrier", logx=False)
    figure(plt, folder, "baseline", "TCP baselines: echo floor and central server",
           series("BASE", "size_bytes", named), "bytes", "ns per request")

    # E3 contended: aggregate rate = sum over PEs of 1/(median time per operation).
    rate = defaultdict(float)
    for r in rows:
        if r["experiment"] == "E3" and "_contended_pe" in r["operation"]:
            rate[(r["transport"], r["scope"], int(r["npes"]))] += 1e3 / r["median"]
    contended = defaultdict(list)
    for (transport, scope, n), mops in rate.items():
        contended[f"fetch_add on one counter ({transport}, {scope})"].append((n, mops, mops))
    figure(plt, folder, "e3", "E3: contended atomics, aggregate rate", contended, "PEs", "million operations per second",
           logx=False, logy=False)


def _depth(rows):
    out = defaultdict(list)
    for r in rows:
        if r["experiment"] == "E2" and r["size_bytes"] == "4096":
            out[f'{r["transport"]}, {r["scope"]}'].append((int(r["operation"].rsplit("_", 1)[1]), r["median"], r["p95"]))
    return out


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    results = Path(sys.argv[1])
    plots(results, summarize(results))
