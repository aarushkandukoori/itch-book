import json
import platform
import subprocess
from pathlib import Path

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np
import pandas as pd

from stats import hist_percentile, share_above

R = Path("results")
F = Path("figures")
F.mkdir(exist_ok=True)


def sh(cmd):
    try:
        return subprocess.run(cmd, capture_output=True, text=True).stdout.strip()
    except OSError:
        return ""


def machine():
    m = {
        "cpu": sh(["sysctl", "-n", "machdep.cpu.brand_string"]),
        "logical_cpus": sh(["sysctl", "-n", "hw.ncpu"]),
        "memory_gb": round(int(sh(["sysctl", "-n", "hw.memsize"]) or 0) / 2**30, 1),
        "l1d_cache_kb": int(sh(["sysctl", "-n", "hw.l1dcachesize"]) or 0) // 1024,
        "l2_cache_kb": int(sh(["sysctl", "-n", "hw.l2cachesize"]) or 0) // 1024,
        "os": platform.platform(),
        "compiler": sh(["clang++", "--version"]).splitlines()[0],
        "compile_flags": "-std=c++20 -O2",
        "note": "shared laptop, other programs were running, no core pinning",
    }
    json.dump(m, open(R / "machine.json", "w"), indent=2)
    return m


def summarise(seg):
    hist = pd.read_csv(R / f"hist_{seg}.csv")
    runs = pd.read_csv(R / f"runs_{seg}.csv")
    tick_ns = runs["tick_ns"].iloc[0]
    out = {"events_timed": int(runs["events"].iloc[0]), "reps": int(runs["rep"].nunique())}
    event_hist = hist[hist["class"].isin(["add", "remove", "replace"])]
    for design in ["map", "flat", "timer_only"]:
        h = event_hist[event_hist["design"] == design].groupby("ticks")["count"].sum()
        d = {f"p{q}_ns": float(hist_percentile(h.index, h.values, q / 100) * tick_ns)
             for q in [50, 90, 99, 99.9]}
        d["max_ns"] = float(h.index.max() * tick_ns)
        d["share_over_1_tick"] = float(share_above(h.index, h.values, 1))
        d["share_over_1000_ns"] = float(share_above(h.index, h.values, 1000 / tick_ns))
        for c in ["add", "remove", "replace"]:
            hc = hist[(hist["design"] == design) & (hist["class"] == c)].groupby("ticks")["count"].sum()
            d[f"{c}_p50_ns"] = float(hist_percentile(hc.index, hc.values, 0.5) * tick_ns)
            d[f"{c}_p99_ns"] = float(hist_percentile(hc.index, hc.values, 0.99) * tick_ns)
        if design != "timer_only":
            hb = hist[(hist["design"] == design) & (hist["class"] == "batch100")].groupby("ticks")["count"].sum()
            d["batch_p50_ns_per_event"] = float(hist_percentile(hb.index, hb.values, 0.5) * tick_ns / 100)
            d["batch_p99_ns_per_event"] = float(hist_percentile(hb.index, hb.values, 0.99) * tick_ns / 100)
            b = runs[runs["design"] == design]["bulk_ns_per_event"]
            d["bulk_ns_per_event_median"] = float(b.median())
            d["bulk_ns_per_event_min"] = float(b.min())
            d["bulk_ns_per_event_max"] = float(b.max())
        out[design] = d
    out["map_over_flat_bulk"] = out["map"]["bulk_ns_per_event_median"] / out["flat"]["bulk_ns_per_event_median"]
    out["map_over_flat_p99"] = out["map"]["p99_ns"] / out["flat"]["p99_ns"]
    return out, hist, tick_ns


def table(summary):
    rows = []
    for design in ["map", "flat"]:
        s = summary[design]
        rows.append({
            "design": design,
            "bulk_ns_per_event_median": round(s["bulk_ns_per_event_median"], 1),
            "bulk_range": f"{s['bulk_ns_per_event_min']:.1f}-{s['bulk_ns_per_event_max']:.1f}",
            "p50_ns": round(s["p50_ns"], 1), "p99_ns": round(s["p99_ns"], 1), "p99.9_ns": round(s["p99.9_ns"], 1),
            "batch_p99_ns_per_event": round(s["batch_p99_ns_per_event"], 1),
        })
    return pd.DataFrame(rows)


def ccdf_figure(results):
    fig, axes = plt.subplots(1, len(results), figsize=(10, 4), sharey=True, squeeze=False)
    for ax, (seg, (summary, hist, tick_ns)) in zip(axes[0], results.items()):
        eh = hist[hist["class"].isin(["add", "remove", "replace"])]
        for design, label in [("map", "std::map levels"), ("flat", "flat sorted array"), ("timer_only", "timer only (no book)")]:
            h = eh[eh["design"] == design].groupby("ticks")["count"].sum().sort_index()
            above = 1 - h.cumsum() / h.sum()          # share of events taking more than this tick value
            ax.step((h.index + 1) * tick_ns, above.clip(lower=1e-8), where="post", label=label,
                    linestyle="--" if design == "timer_only" else "-")
        ax.set_xscale("log"); ax.set_yscale("log")
        ax.set_ylim(1e-7, 1)
        ax.set_title(f"{seg} segment ({summary['events_timed']:,} events x {summary['reps']} runs)")
        ax.set_xlabel("time per event (ns, upper edge of timer tick)")
    axes[0][0].set_ylabel("share of events slower than x")
    axes[0][0].legend()
    fig.tight_layout()
    fig.savefig(F / "latency_ccdf.png", dpi=130, facecolor="white")
    plt.close(fig)


def rank_figure():
    r = pd.read_csv(R / "level_rank.csv")
    fig, ax = plt.subplots(figsize=(6, 4))
    ax.bar(r["rank"], r["count"] / r["count"].sum(), color="tab:blue")
    ax.set_yscale("log")
    ax.set_xlabel("price levels strictly better than the one touched (50 = 50 or more)")
    ax.set_ylabel("share of book events")
    fig.tight_layout()
    fig.savefig(F / "level_rank.png", dpi=130, facecolor="white")
    plt.close(fig)
    return float(r["count"][r["rank"] <= 2].sum() / r["count"].sum())


if __name__ == "__main__":
    m = machine()
    results, full = {}, {"machine": m}
    for seg in ["dev", "holdout"]:
        if (R / f"hist_{seg}.csv").exists():
            results[seg] = summarise(seg)
            full[seg] = results[seg][0]
            table(results[seg][0]).to_csv(R / f"table_{seg}.csv", index=False)
            print(seg); print(table(results[seg][0]).to_string(index=False))
    full["share_events_within_3_best_levels"] = rank_figure()
    full["data"] = json.load(open(R / "data_summary.json"))
    ccdf_figure(results)
    json.dump(full, open(R / "summary.json", "w"), indent=2)
