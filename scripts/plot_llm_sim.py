#!/usr/bin/env python3
import argparse
import csv
import math
import os
import re
from collections import defaultdict

HAS_MATPLOTLIB = True
try:
    import matplotlib

    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
except ModuleNotFoundError:
    HAS_MATPLOTLIB = False
    plt = None


def parse_args() -> argparse.Namespace:
    p = argparse.ArgumentParser(description="Plot Fastpass LLM simulator results")
    p.add_argument("--csv", required=True, help="Input results.csv path")
    p.add_argument("--summary", required=True, help="Output summary.csv path")
    p.add_argument("--summary-scale", default=None, help="Output summary_scale.csv path")
    p.add_argument("--out-dir", required=True, help="Output plot directory")
    p.add_argument("--scale", action="store_true", help="Generate scalability summaries and plots")
    p.add_argument("--paper", action="store_true", help="Generate paper-analog figures")
    p.add_argument("--trace-dir", default=None, help="Directory containing trace CSV files")
    return p.parse_args()


def _as_float(row: dict, key: str, default: float = 0.0) -> float:
    value = row.get(key, "")
    if value is None or value == "":
        return default
    return float(value)


def _as_int(row: dict, key: str, default: int = 0) -> int:
    value = row.get(key, "")
    if value is None or value == "":
        return default
    return int(float(value))


def load_rows(path: str) -> list:
    rows = []
    with open(path, "r", newline="") as f:
        reader = csv.DictReader(f)
        for raw in reader:
            row = {
                "scheduler": raw["scheduler"],
                "seed": _as_int(raw, "seed"),
                "nodes": _as_int(raw, "nodes"),
                "channels": _as_int(raw, "channels"),
                "offered_load": _as_float(raw, "offered_load"),
                "controller_delay_slots": _as_int(raw, "controller_delay_slots"),
                "admitted_load": _as_float(raw, "admitted_load"),
                "utilization": _as_float(raw, "utilization"),
                "p50_delay_slots": _as_float(raw, "p50_delay_slots"),
                "p95_delay_slots": _as_float(raw, "p95_delay_slots"),
                "p99_delay_slots": _as_float(raw, "p99_delay_slots"),
                "max_delay_slots": _as_float(raw, "max_delay_slots"),
                "deadline_slots": _as_int(raw, "deadline_slots"),
                "deadline_miss_rate": _as_float(raw, "deadline_miss_rate"),
                "jain_fairness": _as_float(raw, "jain_fairness"),
                "alloc_pkts_per_slot": _as_float(raw, "alloc_pkts_per_slot"),
                "areq_pkts_per_slot": _as_float(raw, "areq_pkts_per_slot"),
                "offered_load_total": _as_float(raw, "offered_load_total"),
                "admitted_load_per_node": _as_float(raw, "admitted_load_per_node"),
                "batch_compute_us_mean": _as_float(raw, "batch_compute_us_mean"),
                "batch_compute_us_p99": _as_float(raw, "batch_compute_us_p99"),
                "ops_per_batch_mean": _as_float(raw, "ops_per_batch_mean"),
                "control_budget_util": _as_float(raw, "control_budget_util"),
                "requeue_rate": _as_float(raw, "requeue_rate"),
                "backlog_p95": _as_float(raw, "backlog_p95"),
                "backlog_p99": _as_float(raw, "backlog_p99"),
                "rtt_proxy_p99": _as_float(raw, "rtt_proxy_p99"),
                "convergence_slots": _as_int(raw, "convergence_slots", -1),
                "pending_backlog_end": _as_float(raw, "pending_backlog_end"),
            }
            rows.append(row)
    return rows


def mean_ci95(values: list) -> tuple:
    n = len(values)
    if n == 0:
        return 0.0, 0.0
    mean = sum(values) / n
    if n < 2:
        return mean, 0.0
    var = sum((x - mean) ** 2 for x in values) / (n - 1)
    ci = 1.96 * math.sqrt(var / n)
    return mean, ci


def aggregate(rows: list) -> list:
    grouped = defaultdict(list)
    for row in rows:
        key = (
            row["scheduler"],
            row["channels"],
            row["offered_load"],
            row["controller_delay_slots"],
        )
        grouped[key].append(row)

    out = []
    for key, values in grouped.items():
        util_mean, util_ci = mean_ci95([v["utilization"] for v in values])
        p99_mean, p99_ci = mean_ci95([v["p99_delay_slots"] for v in values])
        miss_mean, miss_ci = mean_ci95([v["deadline_miss_rate"] for v in values])
        admitted_mean, admitted_ci = mean_ci95([v["admitted_load"] for v in values])
        out.append(
            {
                "scheduler": key[0],
                "channels": key[1],
                "offered_load": key[2],
                "controller_delay_slots": key[3],
                "n": len(values),
                "admitted_mean": admitted_mean,
                "admitted_ci95": admitted_ci,
                "util_mean": util_mean,
                "util_ci95": util_ci,
                "p99_mean": p99_mean,
                "p99_ci95": p99_ci,
                "miss_mean": miss_mean,
                "miss_ci95": miss_ci,
            }
        )

    out.sort(
        key=lambda x: (
            x["scheduler"],
            x["channels"],
            x["controller_delay_slots"],
            x["offered_load"],
        )
    )
    return out


def aggregate_scale(rows: list) -> list:
    grouped = defaultdict(list)
    for row in rows:
        key = (
            row["scheduler"],
            row["nodes"],
            row["offered_load"],
            row["controller_delay_slots"],
        )
        grouped[key].append(row)

    out = []
    for key, values in grouped.items():
        admitted_mean, admitted_ci = mean_ci95([v["admitted_load"] for v in values])
        admitted_n_mean, admitted_n_ci = mean_ci95([v["admitted_load_per_node"] for v in values])
        p50_mean, _ = mean_ci95([v["p50_delay_slots"] for v in values])
        p95_mean, _ = mean_ci95([v["p95_delay_slots"] for v in values])
        p99_mean, p99_ci = mean_ci95([v["p99_delay_slots"] for v in values])
        miss_mean, miss_ci = mean_ci95([v["deadline_miss_rate"] for v in values])
        alloc_mean, _ = mean_ci95([v["alloc_pkts_per_slot"] for v in values])
        areq_mean, _ = mean_ci95([v["areq_pkts_per_slot"] for v in values])
        batch_mean, batch_ci = mean_ci95([v["batch_compute_us_mean"] for v in values])
        batch_p99_mean, _ = mean_ci95([v["batch_compute_us_p99"] for v in values])
        ops_mean, ops_ci = mean_ci95([v["ops_per_batch_mean"] for v in values])
        offered_total_mean, _ = mean_ci95([v["offered_load_total"] for v in values])

        soft_pass = 0
        for v in values:
            if v["p99_delay_slots"] <= 32.0 and v["deadline_miss_rate"] <= 1e-3:
                soft_pass += 1
        soft_rate = soft_pass / len(values)

        out.append(
            {
                "scheduler": key[0],
                "nodes": key[1],
                "offered_load": key[2],
                "controller_delay_slots": key[3],
                "n": len(values),
                "offered_total_mean": offered_total_mean,
                "admitted_mean": admitted_mean,
                "admitted_ci95": admitted_ci,
                "admitted_per_node_mean": admitted_n_mean,
                "admitted_per_node_ci95": admitted_n_ci,
                "p50_mean": p50_mean,
                "p95_mean": p95_mean,
                "p99_mean": p99_mean,
                "p99_ci95": p99_ci,
                "miss_mean": miss_mean,
                "miss_ci95": miss_ci,
                "alloc_pkts_mean": alloc_mean,
                "areq_pkts_mean": areq_mean,
                "batch_compute_us_mean": batch_mean,
                "batch_compute_us_ci95": batch_ci,
                "batch_compute_us_p99_mean": batch_p99_mean,
                "ops_per_batch_mean": ops_mean,
                "ops_per_batch_ci95": ops_ci,
                "soft_rt_pass_rate": soft_rate,
            }
        )

    out.sort(
        key=lambda x: (
            x["scheduler"],
            x["nodes"],
            x["controller_delay_slots"],
            x["offered_load"],
        )
    )
    return out


def write_summary(path: str, summary_rows: list) -> None:
    os.makedirs(os.path.dirname(path), exist_ok=True)
    fields = [
        "scheduler",
        "channels",
        "offered_load",
        "controller_delay_slots",
        "n",
        "admitted_mean",
        "admitted_ci95",
        "util_mean",
        "util_ci95",
        "p99_mean",
        "p99_ci95",
        "miss_mean",
        "miss_ci95",
    ]
    with open(path, "w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=fields)
        writer.writeheader()
        for row in summary_rows:
            writer.writerow(row)


def write_summary_scale(path: str, summary_rows: list) -> None:
    os.makedirs(os.path.dirname(path), exist_ok=True)
    fields = [
        "scheduler",
        "nodes",
        "offered_load",
        "controller_delay_slots",
        "n",
        "offered_total_mean",
        "admitted_mean",
        "admitted_ci95",
        "admitted_per_node_mean",
        "admitted_per_node_ci95",
        "p50_mean",
        "p95_mean",
        "p99_mean",
        "p99_ci95",
        "miss_mean",
        "miss_ci95",
        "alloc_pkts_mean",
        "areq_pkts_mean",
        "batch_compute_us_mean",
        "batch_compute_us_ci95",
        "batch_compute_us_p99_mean",
        "ops_per_batch_mean",
        "ops_per_batch_ci95",
        "soft_rt_pass_rate",
    ]
    with open(path, "w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=fields)
        writer.writeheader()
        for row in summary_rows:
            writer.writerow(row)


def _scale_rows(summary_scale_rows: list, scheduler: str, offered: float, delay: int) -> list:
    rows = [
        r
        for r in summary_scale_rows
        if r["scheduler"] == scheduler
        and abs(r["offered_load"] - offered) < 1e-12
        and r["controller_delay_slots"] == delay
    ]
    rows.sort(key=lambda r: r["nodes"])
    return rows


def plot_utilization(summary_rows: list, out_dir: str) -> None:
    schedulers = sorted({r["scheduler"] for r in summary_rows})
    channels = sorted({r["channels"] for r in summary_rows})
    delays = sorted({r["controller_delay_slots"] for r in summary_rows})

    for delay in delays:
        fig, axes = plt.subplots(1, len(channels), figsize=(5 * len(channels), 4), sharey=True)
        if len(channels) == 1:
            axes = [axes]

        for ax, ch in zip(axes, channels):
            for sched in schedulers:
                rows = [
                    r
                    for r in summary_rows
                    if r["scheduler"] == sched
                    and r["channels"] == ch
                    and r["controller_delay_slots"] == delay
                ]
                if not rows:
                    continue
                xs = [r["offered_load"] for r in rows]
                ys = [r["util_mean"] for r in rows]
                es = [r["util_ci95"] for r in rows]
                ax.errorbar(xs, ys, yerr=es, marker="o", capsize=3, label=sched)

            ax.set_title(f"channels={ch}, delay={delay}")
            ax.set_xlabel("offered load")
            ax.set_ylabel("utilization")
            ax.grid(True, alpha=0.25)
            ax.set_ylim(bottom=0.0)

        handles, labels = axes[0].get_legend_handles_labels()
        if handles:
            fig.legend(handles, labels, loc="upper center", ncol=len(schedulers))
        fig.tight_layout(rect=(0, 0, 1, 0.92))
        fig.savefig(os.path.join(out_dir, f"utilization_delay_{delay}.png"), dpi=160)
        plt.close(fig)


def _choose_focus(rows: list) -> tuple:
    channels = sorted({r["channels"] for r in rows})
    delays = sorted({r["controller_delay_slots"] for r in rows})

    focus_channel = 4 if 4 in channels else channels[-1]
    focus_delay = 2 if 2 in delays else delays[0]

    focus = [
        r
        for r in rows
        if r["channels"] == focus_channel and r["controller_delay_slots"] == focus_delay
    ]
    return focus, focus_channel, focus_delay


def plot_delay_percentiles(rows: list, out_dir: str) -> None:
    focus_rows, focus_channel, focus_delay = _choose_focus(rows)
    schedulers = sorted({r["scheduler"] for r in focus_rows})

    fig, axes = plt.subplots(1, 3, figsize=(15, 4), sharex=True)
    metric_keys = ["p50_delay_slots", "p95_delay_slots", "p99_delay_slots"]
    metric_labels = ["p50", "p95", "p99"]

    for ax, metric_key, metric_label in zip(axes, metric_keys, metric_labels):
        for sched in schedulers:
            points = defaultdict(list)
            for row in focus_rows:
                if row["scheduler"] == sched:
                    points[row["offered_load"]].append(row[metric_key])
            xs = sorted(points.keys())
            ys = [sum(points[x]) / len(points[x]) for x in xs]
            ax.plot(xs, ys, marker="o", label=sched)

        ax.set_title(metric_label)
        ax.set_xlabel("offered load")
        ax.set_ylabel("delay (slots)")
        ax.grid(True, alpha=0.25)

    handles, labels = axes[0].get_legend_handles_labels()
    if handles:
        fig.legend(handles, labels, loc="upper center", ncol=max(1, len(schedulers)))
    fig.suptitle(f"Delay percentiles (channels={focus_channel}, delay={focus_delay})")
    fig.tight_layout(rect=(0, 0, 1, 0.90))
    fig.savefig(os.path.join(out_dir, "delay_percentiles.png"), dpi=160)
    plt.close(fig)


def plot_delay_cdf(rows: list, out_dir: str) -> None:
    focus_rows, focus_channel, focus_delay = _choose_focus(rows)

    schedulers = sorted({r["scheduler"] for r in focus_rows})
    fig, ax = plt.subplots(figsize=(7, 5))

    for sched in schedulers:
        values = [
            r["p99_delay_slots"]
            for r in focus_rows
            if r["scheduler"] == sched and r["offered_load"] >= 0.85
        ]
        if not values:
            values = [r["p99_delay_slots"] for r in focus_rows if r["scheduler"] == sched]
        if not values:
            continue

        values.sort()
        ys = [(i + 1) / len(values) for i in range(len(values))]
        ax.step(values, ys, where="post", label=sched)

    ax.set_title(f"CDF of p99 delay (channels={focus_channel}, delay={focus_delay})")
    ax.set_xlabel("p99 delay (slots)")
    ax.set_ylabel("CDF")
    ax.grid(True, alpha=0.25)
    ax.legend()
    fig.tight_layout()
    fig.savefig(os.path.join(out_dir, "delay_cdf_p99.png"), dpi=160)
    plt.close(fig)


def plot_scale_throughput(summary_scale_rows: list, out_dir: str) -> None:
    schedulers = [s for s in ["bmatch4", "fp1x1"] if s in {r["scheduler"] for r in summary_scale_rows}]
    delays = sorted({r["controller_delay_slots"] for r in summary_scale_rows})
    offereds = sorted({r["offered_load"] for r in summary_scale_rows})

    fig, axes = plt.subplots(2, len(delays), figsize=(5 * len(delays), 8), sharex=False)
    if len(delays) == 1:
        axes = [[axes[0]], [axes[1]]]

    for col, delay in enumerate(delays):
        ax_total = axes[0][col]
        ax_per_node = axes[1][col]

        for sched in schedulers:
            for load in offereds:
                rows = _scale_rows(summary_scale_rows, sched, load, delay)
                if not rows:
                    continue
                xs = [r["nodes"] for r in rows]
                y_total = [r["admitted_mean"] for r in rows]
                e_total = [r["admitted_ci95"] for r in rows]
                y_node = [r["admitted_per_node_mean"] for r in rows]
                e_node = [r["admitted_per_node_ci95"] for r in rows]
                label = f"{sched} load={load:.2f}"
                ax_total.errorbar(xs, y_total, yerr=e_total, marker="o", capsize=3, label=label)
                ax_per_node.errorbar(xs, y_node, yerr=e_node, marker="o", capsize=3, label=label)

        ax_total.set_title(f"aggregate admitted (delay={delay})")
        ax_total.set_xlabel("nodes")
        ax_total.set_ylabel("admitted load")
        ax_total.grid(True, alpha=0.25)

        ax_per_node.set_title(f"admitted per node (delay={delay})")
        ax_per_node.set_xlabel("nodes")
        ax_per_node.set_ylabel("admitted / node")
        ax_per_node.grid(True, alpha=0.25)

    handles, labels = axes[0][0].get_legend_handles_labels()
    if handles:
        fig.legend(handles, labels, loc="upper center", ncol=2)
    fig.tight_layout(rect=(0, 0, 1, 0.95))
    fig.savefig(os.path.join(out_dir, "scale_throughput_vs_nodes.png"), dpi=160)
    plt.close(fig)


def plot_scale_delay(summary_scale_rows: list, rows: list, out_dir: str) -> None:
    schedulers = [s for s in ["bmatch4", "fp1x1"] if s in {r["scheduler"] for r in summary_scale_rows}]
    delays = sorted({r["controller_delay_slots"] for r in summary_scale_rows})

    fig, axes = plt.subplots(2, 2, figsize=(12, 8))
    metric_map = [
        ("p50_mean", "p50 delay"),
        ("p95_mean", "p95 delay"),
        ("p99_mean", "p99 delay"),
    ]

    for idx, (metric_key, title) in enumerate(metric_map):
        ax = axes[idx // 2][idx % 2]
        for sched in schedulers:
            for delay in delays:
                rows_sel = [
                    r
                    for r in summary_scale_rows
                    if r["scheduler"] == sched
                    and abs(r["offered_load"] - 0.95) < 1e-12
                    and r["controller_delay_slots"] == delay
                ]
                rows_sel.sort(key=lambda r: r["nodes"])
                if not rows_sel:
                    continue
                xs = [r["nodes"] for r in rows_sel]
                ys = [r[metric_key] for r in rows_sel]
                ax.plot(xs, ys, marker="o", label=f"{sched} d={delay}")

        ax.set_title(f"{title} vs nodes (load=0.95)")
        ax.set_xlabel("nodes")
        ax.set_ylabel("slots")
        ax.grid(True, alpha=0.25)

    ax = axes[1][1]
    for sched in schedulers:
        node_points = defaultdict(list)
        for r in rows:
            if r["scheduler"] != sched:
                continue
            if r["offered_load"] < 0.85:
                continue
            ok = 1.0 if (r["p99_delay_slots"] <= 32.0 and r["deadline_miss_rate"] <= 1e-3) else 0.0
            node_points[r["nodes"]].append(ok)
        xs = sorted(node_points.keys())
        ys = [sum(node_points[x]) / len(node_points[x]) for x in xs]
        ax.plot(xs, ys, marker="o", label=sched)

    ax.set_title("soft-RT pass rate vs nodes (high-load)")
    ax.set_xlabel("nodes")
    ax.set_ylabel("pass rate")
    ax.set_ylim(0.0, 1.05)
    ax.grid(True, alpha=0.25)

    handles, labels = axes[0][0].get_legend_handles_labels()
    if handles:
        fig.legend(handles, labels, loc="upper center", ncol=3)
    fig.tight_layout(rect=(0, 0, 1, 0.94))
    fig.savefig(os.path.join(out_dir, "scale_delay_vs_nodes.png"), dpi=160)
    plt.close(fig)


def plot_scale_control(summary_scale_rows: list, out_dir: str) -> None:
    schedulers = [s for s in ["bmatch4", "fp1x1"] if s in {r["scheduler"] for r in summary_scale_rows}]

    fig, axes = plt.subplots(2, 2, figsize=(12, 8))
    metrics = [
        ("alloc_pkts_mean", "alloc packets / slot"),
        ("areq_pkts_mean", "areq packets / slot"),
        ("batch_compute_us_mean", "batch compute us (mean)"),
        ("ops_per_batch_mean", "ops proxy / batch"),
    ]

    for idx, (metric_key, title) in enumerate(metrics):
        ax = axes[idx // 2][idx % 2]
        for sched in schedulers:
            rows_sel = [
                r
                for r in summary_scale_rows
                if r["scheduler"] == sched
                and abs(r["offered_load"] - 0.95) < 1e-12
                and r["controller_delay_slots"] == 2
            ]
            rows_sel.sort(key=lambda r: r["nodes"])
            if not rows_sel:
                continue
            xs = [r["nodes"] for r in rows_sel]
            ys = [r[metric_key] for r in rows_sel]
            ax.plot(xs, ys, marker="o", label=sched)

        ax.set_title(f"{title} vs nodes (load=0.95, delay=2)")
        ax.set_xlabel("nodes")
        ax.grid(True, alpha=0.25)

    handles, labels = axes[0][0].get_legend_handles_labels()
    if handles:
        fig.legend(handles, labels, loc="upper center", ncol=2)
    fig.tight_layout(rect=(0, 0, 1, 0.94))
    fig.savefig(os.path.join(out_dir, "scale_control_vs_nodes.png"), dpi=160)
    plt.close(fig)


def plot_scale_gain(summary_scale_rows: list, out_dir: str) -> None:
    delays = sorted({r["controller_delay_slots"] for r in summary_scale_rows})
    offereds = [x for x in sorted({r["offered_load"] for r in summary_scale_rows}) if x >= 0.85]

    by_key = {}
    for r in summary_scale_rows:
        by_key[(r["scheduler"], r["nodes"], r["offered_load"], r["controller_delay_slots"])] = r

    fig, axes = plt.subplots(1, 2, figsize=(12, 5))
    ax_gain = axes[0]
    ax_delay = axes[1]

    for load in offereds:
        for delay in delays:
            xs = []
            gain_vals = []
            ratio_vals = []
            node_set = sorted({r["nodes"] for r in summary_scale_rows})
            for node in node_set:
                b4 = by_key.get(("bmatch4", node, load, delay))
                fp = by_key.get(("fp1x1", node, load, delay))
                if b4 is None or fp is None:
                    continue
                if fp["admitted_mean"] <= 0.0 or b4["p99_mean"] <= 0.0:
                    continue
                xs.append(node)
                gain_vals.append(b4["admitted_mean"] / fp["admitted_mean"])
                ratio_vals.append(fp["p99_mean"] / b4["p99_mean"])

            if xs:
                label = f"load={load:.2f}, d={delay}"
                ax_gain.plot(xs, gain_vals, marker="o", label=label)
                ax_delay.plot(xs, ratio_vals, marker="o", label=label)

    ax_gain.set_title("admitted gain bmatch4/fp1x1")
    ax_gain.set_xlabel("nodes")
    ax_gain.set_ylabel("ratio")
    ax_gain.grid(True, alpha=0.25)

    ax_delay.set_title("p99 delay ratio fp1x1/bmatch4")
    ax_delay.set_xlabel("nodes")
    ax_delay.set_ylabel("ratio")
    ax_delay.grid(True, alpha=0.25)

    handles, labels = ax_gain.get_legend_handles_labels()
    if handles:
        fig.legend(handles, labels, loc="upper center", ncol=3)
    fig.tight_layout(rect=(0, 0, 1, 0.90))
    fig.savefig(os.path.join(out_dir, "scale_gain_vs_nodes.png"), dpi=160)
    plt.close(fig)


def _ecdf(values: list) -> tuple:
    if not values:
        return [], []
    xs = sorted(values)
    ys = [(i + 1) / len(xs) for i in range(len(xs))]
    return xs, ys


def _mean_points(rows: list, x_key: str, y_key: str) -> tuple:
    grouped = defaultdict(list)
    for row in rows:
        grouped[row[x_key]].append(row[y_key])
    xs = sorted(grouped.keys())
    ys = [sum(grouped[x]) / len(grouped[x]) for x in xs]
    return xs, ys


def load_traces(trace_dir: str) -> list:
    traces = []
    if trace_dir is None or not os.path.isdir(trace_dir):
        return traces

    for name in sorted(os.listdir(trace_dir)):
        if not name.endswith(".csv"):
            continue
        path = os.path.join(trace_dir, name)
        with open(path, "r", newline="") as f:
            reader = csv.DictReader(f)
            rows = []
            src_cols = []
            for raw in reader:
                if not src_cols:
                    src_cols = [k for k in raw.keys() if k.startswith("src") and k.endswith("_served")]
                row = {
                    "window_idx": int(raw.get("window_idx", "0")),
                    "slot_start": int(raw.get("slot_start", "0")),
                    "slot_end": int(raw.get("slot_end", "0")),
                    "window_slots": int(raw.get("window_slots", "0")),
                    "requested": float(raw.get("requested", "0") or 0.0),
                    "served": float(raw.get("served", "0") or 0.0),
                    "requeued": float(raw.get("requeued", "0") or 0.0),
                    "backlog_mean": float(raw.get("backlog_mean", "0") or 0.0),
                    "backlog_max": float(raw.get("backlog_max", "0") or 0.0),
                    "share_stddev": float(raw.get("share_stddev", "0") or 0.0),
                    "share_cov": float(raw.get("share_cov", "0") or 0.0),
                    "jain_fairness": float(raw.get("jain_fairness", "0") or 0.0),
                    "src_served": {},
                }
                for c in src_cols:
                    row["src_served"][c] = float(raw.get(c, "0") or 0.0)
                rows.append(row)

        sched = "unknown"
        for candidate in ["bmatch4", "fp1x1", "random"]:
            if candidate in name:
                sched = candidate
                break
        ch = re.search(r"ch(\d+)", name)
        load = re.search(r"load([0-9.]+)", name)
        delay = re.search(r"d(\d+)", name)
        seed = re.search(r"seed(\d+)", name)

        traces.append(
            {
                "name": name,
                "path": path,
                "scheduler": sched,
                "channels": int(ch.group(1)) if ch else -1,
                "offered_load": float(load.group(1)) if load else -1.0,
                "delay": int(delay.group(1)) if delay else -1,
                "seed": int(seed.group(1)) if seed else -1,
                "rows": rows,
            }
        )

    return traces


def plot_paper_controller_scaling(rows: list, out_dir: str) -> None:
    delays = sorted({r["controller_delay_slots"] for r in rows})
    channels = sorted({r["channels"] for r in rows})
    schedulers = [s for s in ["bmatch4", "fp1x1", "random"] if s in {r["scheduler"] for r in rows}]

    fig, axes = plt.subplots(2, len(delays), figsize=(5 * len(delays), 8), sharex=True)
    if len(delays) == 1:
        axes = [[axes[0]], [axes[1]]]

    for col, delay in enumerate(delays):
        ax_adm = axes[0][col]
        ax_ctl = axes[1][col]
        for sched in schedulers:
            for ch in channels:
                subset = [
                    r
                    for r in rows
                    if r["scheduler"] == sched
                    and r["channels"] == ch
                    and r["controller_delay_slots"] == delay
                ]
                if not subset:
                    continue
                xs, ys_adm = _mean_points(subset, "offered_load", "admitted_load")
                _, ys_ctl = _mean_points(subset, "offered_load", "control_budget_util")
                label = f"{sched} ch={ch}"
                ax_adm.plot(xs, ys_adm, marker="o", label=label)
                ax_ctl.plot(xs, ys_ctl, marker="o", label=label)

        ax_adm.set_title(f"admitted vs offered (delay={delay})")
        ax_adm.set_xlabel("offered load")
        ax_adm.set_ylabel("admitted load")
        ax_adm.grid(True, alpha=0.25)
        ax_ctl.set_title(f"control budget util vs offered (delay={delay})")
        ax_ctl.set_xlabel("offered load")
        ax_ctl.set_ylabel("control budget util")
        ax_ctl.grid(True, alpha=0.25)

    handles, labels = axes[0][0].get_legend_handles_labels()
    if handles:
        fig.legend(handles, labels, loc="upper center", ncol=3)
    fig.tight_layout(rect=(0, 0, 1, 0.95))
    fig.savefig(os.path.join(out_dir, "fig1_controller_scaling.png"), dpi=160)
    plt.close(fig)


def plot_paper_delay_queue(rows: list, traces: list, out_dir: str) -> None:
    focus = [r for r in rows if r["channels"] == 4 and r["offered_load"] >= 0.85]
    if not focus:
        focus = rows
    schedulers = [s for s in ["bmatch4", "fp1x1", "random"] if s in {r["scheduler"] for r in focus}]

    fig, axes = plt.subplots(2, 2, figsize=(12, 8))
    ax_delay = axes[0][0]
    ax_backlog = axes[0][1]
    ax_rtt = axes[1][0]
    ax_ts = axes[1][1]

    for sched in schedulers:
        subset = [r for r in focus if r["scheduler"] == sched]
        xs, ys = _ecdf([r["p99_delay_slots"] for r in subset])
        if xs:
            ax_delay.step(xs, ys, where="post", label=sched)
        xs, ys = _ecdf([r["backlog_p99"] for r in subset])
        if xs:
            ax_backlog.step(xs, ys, where="post", label=sched)
        xs, ys = _ecdf([r["rtt_proxy_p99"] for r in subset])
        if xs:
            ax_rtt.step(xs, ys, where="post", label=sched)

    ax_delay.set_title("scheduling delay CDF (p99 across runs)")
    ax_delay.set_xlabel("delay slots")
    ax_delay.set_ylabel("CDF")
    ax_delay.grid(True, alpha=0.25)
    ax_backlog.set_title("backlog depth CDF (p99 proxy)")
    ax_backlog.set_xlabel("backlog units")
    ax_backlog.set_ylabel("CDF")
    ax_backlog.grid(True, alpha=0.25)
    ax_rtt.set_title("RTT proxy CDF (p99)")
    ax_rtt.set_xlabel("RTT proxy slots")
    ax_rtt.set_ylabel("CDF")
    ax_rtt.grid(True, alpha=0.25)

    for tr in traces[:3]:
        xs = [r["window_idx"] for r in tr["rows"]]
        ys = [r["backlog_mean"] for r in tr["rows"]]
        if xs:
            ax_ts.plot(xs, ys, marker=".", label=tr["name"])
    ax_ts.set_title("backlog time-series (trace windows)")
    ax_ts.set_xlabel("window index")
    ax_ts.set_ylabel("backlog mean")
    ax_ts.grid(True, alpha=0.25)

    for ax in [ax_delay, ax_backlog, ax_rtt, ax_ts]:
        handles, labels = ax.get_legend_handles_labels()
        if handles:
            ax.legend(fontsize=8)

    fig.tight_layout()
    fig.savefig(os.path.join(out_dir, "fig2_delay_queue_proxy.png"), dpi=160)
    plt.close(fig)


def _first_trace_by_sched(traces: list, scheduler: str):
    for tr in traces:
        if tr["scheduler"] == scheduler:
            return tr
    return None


def _find_convergence_window(trace_rows: list, threshold: float = 0.05, k_windows: int = 3) -> int:
    stable = 0
    for r in trace_rows:
        if r["share_cov"] < threshold:
            stable += 1
        else:
            stable = 0
        if stable >= k_windows:
            return r["window_idx"]
    return -1


def plot_paper_convergence(rows: list, traces: list, out_dir: str) -> None:
    fig, axes = plt.subplots(2, 2, figsize=(13, 8), sharex=False)
    targets = [("bmatch4", axes[0][0], axes[1][0]), ("fp1x1", axes[0][1], axes[1][1])]

    for sched, ax_tp, ax_cov in targets:
        tr = _first_trace_by_sched(traces, sched)
        if tr is None or not tr["rows"]:
            ax_tp.set_title(f"{sched} trace unavailable")
            ax_cov.set_title(f"{sched} trace unavailable")
            continue

        src_keys = sorted(tr["rows"][0]["src_served"].keys())
        for src in src_keys:
            xs = [r["window_idx"] for r in tr["rows"]]
            ys = [
                (r["src_served"].get(src, 0.0) / r["window_slots"]) if r["window_slots"] > 0 else 0.0
                for r in tr["rows"]
            ]
            ax_tp.plot(xs, ys, linewidth=1.0, alpha=0.8)

        conv_w = _find_convergence_window(tr["rows"])
        xs = [r["window_idx"] for r in tr["rows"]]
        cov = [r["share_cov"] for r in tr["rows"]]
        stdv = [r["share_stddev"] for r in tr["rows"]]
        ax_cov.plot(xs, cov, marker="o", label="share CoV")
        ax_cov.plot(xs, stdv, marker="x", label="share stddev")
        if conv_w >= 0:
            ax_cov.axvline(conv_w, color="tab:green", linestyle="--", linewidth=1.2, label="convergence")

        ax_tp.set_title(f"{sched}: per-source throughput/window")
        ax_tp.set_xlabel("window index")
        ax_tp.set_ylabel("served per slot")
        ax_tp.grid(True, alpha=0.25)
        ax_cov.set_title(f"{sched}: fairness dispersion")
        ax_cov.set_xlabel("window index")
        ax_cov.set_ylabel("value")
        ax_cov.grid(True, alpha=0.25)
        ax_cov.legend(fontsize=8)

    fig.tight_layout()
    fig.savefig(os.path.join(out_dir, "fig3_convergence_share.png"), dpi=160)
    plt.close(fig)


def plot_paper_requeue(rows: list, traces: list, out_dir: str) -> None:
    fig, axes = plt.subplots(1, 2, figsize=(12, 5))
    ax_rate = axes[0]
    ax_growth = axes[1]

    focus = [r for r in rows if r["channels"] == 4]
    if not focus:
        focus = rows
    schedulers = [s for s in ["bmatch4", "fp1x1", "random"] if s in {r["scheduler"] for r in focus}]
    delays = sorted({r["controller_delay_slots"] for r in focus})

    for sched in schedulers:
        for delay in delays:
            subset = [
                r for r in focus
                if r["scheduler"] == sched and r["controller_delay_slots"] == delay
            ]
            if not subset:
                continue
            xs, ys = _mean_points(subset, "offered_load", "requeue_rate")
            ax_rate.plot(xs, ys, marker="o", label=f"{sched} d={delay}")

    ax_rate.set_title("late-allocation requeue rate vs load")
    ax_rate.set_xlabel("offered load")
    ax_rate.set_ylabel("requeue rate")
    ax_rate.grid(True, alpha=0.25)
    if ax_rate.get_legend_handles_labels()[0]:
        ax_rate.legend(fontsize=8)

    for tr in traces[:3]:
        backlog = [r["backlog_mean"] for r in tr["rows"]]
        episodes = []
        count = 0
        prev = None
        for b in backlog:
            if prev is not None and b > prev:
                count += 1
            episodes.append(count)
            prev = b
        xs = [r["window_idx"] for r in tr["rows"]]
        if xs:
            ax_growth.plot(xs, episodes, marker=".", label=tr["name"])

    ax_growth.set_title("backlog growth episodes (cumulative)")
    ax_growth.set_xlabel("window index")
    ax_growth.set_ylabel("episode count")
    ax_growth.grid(True, alpha=0.25)
    if ax_growth.get_legend_handles_labels()[0]:
        ax_growth.legend(fontsize=8)

    fig.tight_layout()
    fig.savefig(os.path.join(out_dir, "fig4_requeue_pressure.png"), dpi=160)
    plt.close(fig)


def _draw_heatmap(ax, data, x_labels, y_labels, title, vmin=None, vmax=None):
    img = ax.imshow(data, aspect="auto", origin="lower", vmin=vmin, vmax=vmax, cmap="viridis")
    ax.set_xticks(range(len(x_labels)))
    ax.set_xticklabels([str(x) for x in x_labels])
    ax.set_yticks(range(len(y_labels)))
    ax.set_yticklabels([f"{y:.2f}" for y in y_labels])
    ax.set_xlabel("controller delay")
    ax.set_ylabel("offered load")
    ax.set_title(title)
    for iy in range(len(y_labels)):
        for ix in range(len(x_labels)):
            val = data[iy][ix]
            if not math.isnan(val):
                ax.text(ix, iy, f"{val:.2f}", ha="center", va="center", color="w", fontsize=8)
    return img


def plot_paper_soft_rt_heatmap(rows: list, out_dir: str) -> None:
    schedulers = [s for s in ["bmatch4", "fp1x1", "random"] if s in {r["scheduler"] for r in rows}]
    channels = sorted({r["channels"] for r in rows})
    offered = sorted({r["offered_load"] for r in rows})
    delays = sorted({r["controller_delay_slots"] for r in rows})

    fig, axes = plt.subplots(len(schedulers), len(channels), figsize=(4 * len(channels), 3.5 * len(schedulers)))
    if len(schedulers) == 1:
        axes = [axes]
    if len(channels) == 1:
        axes = [[ax] for ax in axes]

    for ri, sched in enumerate(schedulers):
        for ci, ch in enumerate(channels):
            mat = []
            for load in offered:
                row_vals = []
                for delay in delays:
                    subset = [
                        r for r in rows
                        if r["scheduler"] == sched
                        and r["channels"] == ch
                        and abs(r["offered_load"] - load) < 1e-12
                        and r["controller_delay_slots"] == delay
                    ]
                    if not subset:
                        row_vals.append(float("nan"))
                        continue
                    ok = [
                        1.0 if (r["p99_delay_slots"] <= 32.0 and r["deadline_miss_rate"] <= 1e-3) else 0.0
                        for r in subset
                    ]
                    row_vals.append(sum(ok) / len(ok))
                mat.append(row_vals)
            ax = axes[ri][ci]
            img = _draw_heatmap(ax, mat, delays, offered, f"{sched} ch={ch}", vmin=0.0, vmax=1.0)

    fig.colorbar(img, ax=[ax for row_ax in axes for ax in row_ax], shrink=0.85, label="pass rate")
    fig.tight_layout()
    fig.savefig(os.path.join(out_dir, "fig5_soft_rt_heatmap.png"), dpi=160)
    plt.close(fig)


def plot_paper_gain_heatmap(rows: list, out_dir: str) -> None:
    channels = sorted({r["channels"] for r in rows})
    offered = sorted({r["offered_load"] for r in rows})
    delays = sorted({r["controller_delay_slots"] for r in rows})

    fig, axes = plt.subplots(1, len(channels), figsize=(4.5 * len(channels), 4), sharey=True)
    if len(channels) == 1:
        axes = [axes]
    max_ratio = 1.0
    mats = []
    for ch in channels:
        mat = []
        for load in offered:
            row_vals = []
            for delay in delays:
                b4 = [
                    r["admitted_load"] for r in rows
                    if r["scheduler"] == "bmatch4"
                    and r["channels"] == ch
                    and abs(r["offered_load"] - load) < 1e-12
                    and r["controller_delay_slots"] == delay
                ]
                fp = [
                    r["admitted_load"] for r in rows
                    if r["scheduler"] == "fp1x1"
                    and r["channels"] == ch
                    and abs(r["offered_load"] - load) < 1e-12
                    and r["controller_delay_slots"] == delay
                ]
                if not b4 or not fp:
                    ratio = float("nan")
                else:
                    ratio = (sum(b4) / len(b4)) / (sum(fp) / len(fp))
                    if not math.isnan(ratio):
                        max_ratio = max(max_ratio, ratio)
                row_vals.append(ratio)
            mat.append(row_vals)
        mats.append((ch, mat))

    for ax, (ch, mat) in zip(axes, mats):
        img = _draw_heatmap(ax, mat, delays, offered, f"bmatch4/fp1x1 gain ch={ch}", vmin=1.0, vmax=max_ratio)
        ax.set_ylabel("offered load")
    fig.colorbar(img, ax=axes, shrink=0.85, label="admitted load ratio")
    fig.tight_layout()
    fig.savefig(os.path.join(out_dir, "fig6_bmatch4_gain_heatmap.png"), dpi=160)
    plt.close(fig)


def write_paper_readme(results_dir: str) -> None:
    path = os.path.join(results_dir, "README_paper.md")
    lines = [
        "# Paper-Analog Result Categories",
        "",
        "- `fig1_controller_scaling.png`: admitted load and control-budget utilization vs offered load (split by channels and controller delay).",
        "- `fig2_delay_queue_proxy.png`: scheduling-delay CDF, backlog proxy CDF/time-series, and RTT-proxy CDF.",
        "- `fig3_convergence_share.png`: per-source throughput convergence and fairness dispersion (stddev/CoV) over windows.",
        "- `fig4_requeue_pressure.png`: requeue-rate vs load and backlog growth episode trajectories.",
        "- `fig5_soft_rt_heatmap.png`: soft-RT pass-rate heatmaps for `p99_delay_slots <= 32` and `deadline_miss_rate <= 1e-3`.",
        "- `fig6_bmatch4_gain_heatmap.png`: admitted-load gain heatmap `bmatch4/fp1x1`.",
        "",
        "## Metric Definitions",
        "",
        "- `control_budget_util = batch_compute_us_mean / (batch_size * timeslot_ns / 1000)`.",
        "- `requeue_rate = total_requeued / total_requested`.",
        "- `backlog_p95`, `backlog_p99`: percentiles of per-slot backlog proxy (`scheduler_pending + controller_pending`).",
        "- `rtt_proxy_slots = 2 * (controller_delay_slots + scheduling_delay_slots)` and `rtt_proxy_p99` is its p99.",
        "- `convergence_slots`: first slot where share CoV remains below threshold for `K` windows in sequence.",
    ]
    with open(path, "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")


def derive_summary_scale_path(summary_path: str) -> str:
    d = os.path.dirname(summary_path)
    if not d:
        return "summary_scale.csv"
    return os.path.join(d, "summary_scale.csv")


def main() -> int:
    args = parse_args()
    os.makedirs(args.out_dir, exist_ok=True)

    rows = load_rows(args.csv)
    if not rows:
        raise RuntimeError(f"No data rows found in {args.csv}")

    summary_rows = aggregate(rows)
    write_summary(args.summary, summary_rows)

    summary_scale_path = args.summary_scale
    summary_scale_rows = None
    if args.scale or args.paper:
        summary_scale_rows = aggregate_scale(rows)
        if summary_scale_path is None and args.scale:
            summary_scale_path = derive_summary_scale_path(args.summary)
        if summary_scale_path is not None:
            write_summary_scale(summary_scale_path, summary_scale_rows)

    if not HAS_MATPLOTLIB:
        note_path = os.path.join(args.out_dir, "PLOT_DEPENDENCY.txt")
        with open(note_path, "w", encoding="utf-8") as f:
            f.write(
                "matplotlib is not installed; plots were skipped.\n"
                "Install matplotlib and rerun scripts/plot_llm_sim.py.\n"
            )
        print(f"wrote summary: {args.summary}")
        if (args.scale or args.paper) and summary_scale_path is not None:
            print(f"wrote scale summary: {summary_scale_path}")
        print(f"plot skipped (missing matplotlib), note: {note_path}")
        return 0

    if args.paper:
        traces = load_traces(args.trace_dir)
        plot_paper_controller_scaling(rows, args.out_dir)
        plot_paper_delay_queue(rows, traces, args.out_dir)
        plot_paper_convergence(rows, traces, args.out_dir)
        plot_paper_requeue(rows, traces, args.out_dir)
        plot_paper_soft_rt_heatmap(rows, args.out_dir)
        plot_paper_gain_heatmap(rows, args.out_dir)
        write_paper_readme(os.path.dirname(args.out_dir))
    elif args.scale:
        plot_scale_throughput(summary_scale_rows, args.out_dir)
        plot_scale_delay(summary_scale_rows, rows, args.out_dir)
        plot_scale_control(summary_scale_rows, args.out_dir)
        plot_scale_gain(summary_scale_rows, args.out_dir)
    else:
        plot_utilization(summary_rows, args.out_dir)
        plot_delay_percentiles(rows, args.out_dir)
        plot_delay_cdf(rows, args.out_dir)

    print(f"wrote summary: {args.summary}")
    if (args.scale or args.paper) and summary_scale_path is not None:
        print(f"wrote scale summary: {summary_scale_path}")
    print(f"wrote plots:   {args.out_dir}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
