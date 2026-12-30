#!/usr/bin/env python3
"""Run alternating A/B rounds comparing baseline (-test.app) vs candidate (ZiSnap.app).

Enforces parameter parity, separates quick diagnostic vs formal acceptance modes,
and reports G, failure rate, settings_released, and per-round raw spreads.
"""

from __future__ import annotations

import argparse
import json
import statistics
import subprocess
import sys
from pathlib import Path
from typing import Any

NOT_COLLECTED = "未采集"


def validate_comparable(baseline_entry: dict[str, Any], candidate_entry: dict[str, Any]) -> None:
    """Reject A/B comparison if run parameters do not match."""
    bp = baseline_entry.get("params") or {}
    cp = candidate_entry.get("params") or {}
    keys = ("scenario", "l0_runs", "l1_count", "idle_sec", "g_idle_sec")
    mismatches = [f"{k}: baseline={bp.get(k)!r} vs candidate={cp.get(k)!r}" for k in keys if bp.get(k) != cp.get(k)]
    if mismatches:
        raise ValueError("Incompatible A/B parameters: " + "; ".join(mismatches))


def run_one(app: Path, out: Path, scenario: str, l0_runs: int, l1_count: int, idle_sec: int, g_idle_sec: int) -> dict[str, Any]:
    cmd = [
        sys.executable,
        "-B",
        "tools/perf/benchmark_runner.py",
        "--app",
        str(app),
        "--out",
        str(out),
        "--scenario",
        scenario,
        "--l0-runs",
        str(l0_runs),
        "--l1-count",
        str(l1_count),
        "--idle-sec",
        str(idle_sec),
        "--g-idle-sec",
        str(g_idle_sec),
    ]
    subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL)
    return json.loads((out / "summary.json").read_text(encoding="utf-8"))


def extract_metric(entry: dict[str, Any], path: tuple[str, ...]) -> Any:
    cur: Any = entry
    for k in path:
        if not isinstance(cur, dict) or k not in cur:
            return None
        cur = cur[k]
    return cur


def compare_results(results: dict[str, list[dict[str, Any]]], scenario: str) -> list[dict[str, Any]]:
    for b_entry, c_entry in zip(results["baseline"], results["candidate"]):
        validate_comparable(b_entry, c_entry)

    metrics: list[tuple[str, tuple[str, ...]]] = []
    if scenario == "l1_m1_g":
        metrics = [
            ("L1 T6-T0 P50 (ms)", ("l1_m1_g", "l1_t6_minus_t0_ms", "p50")),
            ("L1 T6-T0 P95 (ms)", ("l1_m1_g", "l1_t6_minus_t0_ms", "p95")),
            ("L1 failure rate", ("l1_m1_g", "failure_rate")),
            ("shareable P50 (ms)", ("l1_m1_g", "l1_shareable_ms", "p50")),
            ("windows P50 (ms)", ("l1_m1_g", "l1_windows_ms", "p50")),
            ("shot P50 (ms)", ("l1_m1_g", "l1_shot_ms", "p50")),
            ("shot P95 (ms)", ("l1_m1_g", "l1_shot_ms", "p95")),
            ("from_cgimage P50 (ms)", ("l1_m1_g", "l1_from_cgimage_ms", "p50")),
            ("show P50 (ms)", ("l1_m1_g", "l1_show_ms", "p50")),
            ("focus P50 (ms)", ("l1_m1_g", "l1_focus_ms", "p50")),
            ("first_paint P50 (ms)", ("l1_m1_g", "l1_first_paint_after_focus_ms", "p50")),
            ("peak (MiB)", ("l1_m1_g", "process_peak_mib")),
            ("G10 30s (MiB)", ("l1_m1_g", "g10_30s_mib")),
            ("G100 30s (MiB)", ("l1_m1_g", "g100_30s_mib")),
            ("G formal delta (MiB)", ("l1_m1_g", "g_formal_delta_mib")),
            ("G diag delta (MiB)", ("l1_m1_g", "g_diagnostic", "delta_mib")),
            ("M1 t30 (MiB)", ("l1_m1_g", "m1_t30_mib")),
            ("M1 t180 (MiB)", ("l1_m1_g", "m1_t180_mib")),
            ("M1 end (MiB)", ("l1_m1_g", "m1_end_mib")),
        ]
    elif scenario == "l0":
        metrics = [
            ("L0 T6-T0 P50 (ms)", ("l0", "t6_minus_t0_ms", "p50")),
            ("L0 T6-T0 P95 (ms)", ("l0", "t6_minus_t0_ms", "p95")),
            ("L0 failure rate", ("l0", "failure_rate")),
            ("shareable P50 (ms)", ("l0", "shareable_ms", "p50")),
            ("shot P50 (ms)", ("l0", "shot_ms", "p50")),
            ("from_cgimage P50 (ms)", ("l0", "from_cgimage_ms", "p50")),
            ("show P50 (ms)", ("l0", "show_ms", "p50")),
            ("focus P50 (ms)", ("l0", "focus_ms", "p50")),
            ("first_paint P50 (ms)", ("l0", "first_paint_after_focus_ms", "p50")),
            ("L2 toolbar P95 (ms)", ("l0", "l2_toolbar_ms", "p95")),
        ]
    elif scenario == "m0":
        metrics = [
            ("M0 before_close (MiB)", ("m0", "before_close_mib")),
            ("M0 t30 (MiB)", ("m0", "t30_mib")),
            ("M0 t60 (MiB)", ("m0", "t60_mib")),
            ("M0 t180 (MiB)", ("m0", "t180_mib")),
            ("M0 end (MiB)", ("m0", "end_mib")),
            ("M0 peak (MiB)", ("m0", "peak_mib")),
            ("idle wakeups/s", ("m0", "idle_wakeups_per_s")),
        ]

    rows: list[dict[str, Any]] = []
    for name, path in metrics:
        b_vals = [v for e in results["baseline"] if isinstance((v := extract_metric(e, path)), (int, float))]
        c_vals = [v for e in results["candidate"] if isinstance((v := extract_metric(e, path)), (int, float))]
        bm = round(statistics.median(b_vals), 3) if b_vals else None
        cm = round(statistics.median(c_vals), 3) if c_vals else None
        delta = round(cm - bm, 3) if (bm is not None and cm is not None) else None
        rows.append(
            {
                "metric": name,
                "baseline_values": b_vals,
                "candidate_values": c_vals,
                "baseline_median": bm,
                "candidate_median": cm,
                "delta": delta,
            }
        )
    return rows


def main() -> int:
    p = argparse.ArgumentParser(description="Alternating A/B benchmark harness for Zi-Snap")
    p.add_argument("--baseline", type=Path, default=Path("build-local/ZiSnap-test.app"))
    p.add_argument("--candidate", type=Path, default=Path("build-local/ZiSnap.app"))
    p.add_argument("--out", type=Path, required=True)
    p.add_argument("--scenario", choices=["l0", "l1_m1_g", "m0"], default="l1_m1_g")
    p.add_argument("--mode", choices=["formal", "diagnostic"], default="formal")
    p.add_argument("--rounds", type=int, default=3)
    p.add_argument("--l0-runs", type=int, default=None)
    p.add_argument("--l1-count", type=int, default=None)
    p.add_argument("--idle-sec", type=int, default=None)
    p.add_argument("--g-idle-sec", type=int, default=None)
    args = p.parse_args()

    # Formal defaults meet Section 7.1 acceptance criteria; diagnostic mode must be explicitly selected.
    if args.mode == "formal":
        l0_runs = args.l0_runs if args.l0_runs is not None else 20
        l1_count = args.l1_count if args.l1_count is not None else 100
        idle_sec = args.idle_sec if args.idle_sec is not None else 180
        g_idle_sec = args.g_idle_sec if args.g_idle_sec is not None else 30
    else:
        l0_runs = args.l0_runs if args.l0_runs is not None else 5
        l1_count = args.l1_count if args.l1_count is not None else 21
        idle_sec = args.idle_sec if args.idle_sec is not None else 30
        g_idle_sec = args.g_idle_sec if args.g_idle_sec is not None else 5

    args.out.mkdir(parents=True, exist_ok=True)
    results: dict[str, list[dict[str, Any]]] = {"baseline": [], "candidate": []}
    for r in range(1, args.rounds + 1):
        order = (
            [("baseline", args.baseline), ("candidate", args.candidate)]
            if r % 2 == 1
            else [("candidate", args.candidate), ("baseline", args.baseline)]
        )
        for label, app in order:
            print(f"[ab:{args.mode}] Round {r}/{args.rounds} - {label} ({args.scenario})", flush=True)
            res = run_one(app, args.out / f"r{r}_{label}", args.scenario, l0_runs, l1_count, idle_sec, g_idle_sec)
            results[label].append(res)

    comparison = compare_results(results, args.scenario)
    payload = {
        "mode": args.mode,
        "scenario": args.scenario,
        "params": {
            "rounds": args.rounds,
            "l0_runs": l0_runs,
            "l1_count": l1_count,
            "idle_sec": idle_sec,
            "g_idle_sec": g_idle_sec,
        },
        "comparison": comparison,
        "raw": results,
    }
    (args.out / "ab_results.json").write_text(json.dumps(payload, indent=2, ensure_ascii=False), encoding="utf-8")

    print(f"\nMode: {args.mode} | Scenario: {args.scenario} | Rounds: {args.rounds}")
    print(f"{'Metric':<28} {'Baseline (med)':>15} {'Candidate (med)':>16} {'Delta':>10}")
    print("-" * 74)
    for row in comparison:
        bm = NOT_COLLECTED if row["baseline_median"] is None else f"{row['baseline_median']:.3f}"
        cm = NOT_COLLECTED if row["candidate_median"] is None else f"{row['candidate_median']:.3f}"
        dl = NOT_COLLECTED if row["delta"] is None else f"{row['delta']:+.3f}"
        print(f"{row['metric']:<28} {bm:>15} {cm:>16} {dl:>10}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
