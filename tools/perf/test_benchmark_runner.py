#!/usr/bin/env python3
"""Deterministic unit tests for benchmark_runner.py and ab_compare.py (PERF-01)."""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import ab_compare  # noqa: E402
import benchmark_runner as br  # noqa: E402


def make_samples(duration_s: int, base_mib: float = 35.0, slope: float = 0.0) -> list[dict]:
    samples = []
    for sec in range(0, duration_s + 1):
        mib = round(base_mib + slope * sec, 3)
        samples.append(
            {
                "ts_ns": sec * 1_000_000_000,
                "elapsed_s": float(sec),
                "phys_footprint_mib": mib,
                "peak_phys_footprint_mib": round(mib + 1.0, 3),
                "resident_mib": mib,
                "user_time_ms": 100.0 + sec * 0.1,
                "system_time_ms": 50.0 + sec * 0.05,
                "pkg_idle_wkups": 10 + sec * 2,
                "interrupt_wkups": 5 + sec,
            }
        )
    return samples


class BenchmarkRunnerTests(unittest.TestCase):
    def test_short_m0_15s_does_not_fabricate_t180(self) -> None:
        samples = make_samples(18, base_mib=40.0)
        summary = br.summarize_idle_series(samples, requested_idle_sec=15)
        self.assertEqual(summary["mode"], "quick_diagnostic")
        self.assertIsNotNone(summary["t0_mib"])
        self.assertIsNotNone(summary["t5_mib"])
        self.assertIsNone(summary["t30_mib"])
        self.assertIsNone(summary["t60_mib"])
        self.assertIsNone(summary["t180_mib"])
        self.assertEqual(summary["end_mib"], 40.0)
        self.assertEqual(br.format_opt_mib(summary["t180_mib"]), br.NOT_COLLECTED)

    def test_formal_m0_180s_populates_all_fixed_timepoints(self) -> None:
        samples = make_samples(183, base_mib=24.5)
        summary = br.summarize_idle_series(samples, requested_idle_sec=180)
        self.assertEqual(summary["mode"], "formal")
        for sec in (0, 2, 5, 20, 30, 60, 180):
            self.assertEqual(summary[f"t{sec}_mib"], 24.5)
        self.assertEqual(summary["end_mib"], 24.5)
        self.assertIsNotNone(summary["idle_cpu_pct"])
        self.assertIsNotNone(summary["idle_wakeups_per_s"])

    def test_g_21_5s_and_30_5s_never_produce_formal_g(self) -> None:
        for count in (21, 30):
            cp10 = br.summarize_idle_series(make_samples(8, 34.0), 5)
            cp_end = br.summarize_idle_series(make_samples(8, 34.2), 5)
            checkpoints = [
                {
                    "capture_index": 10,
                    "requested_wait_sec": 5,
                    "actual_wait_sec": cp10["actual_idle_sec"],
                    "t30_mib": cp10["t30_mib"],
                    "end_mib": cp10["end_mib"],
                },
                {
                    "capture_index": count,
                    "requested_wait_sec": 5,
                    "actual_wait_sec": cp_end["actual_idle_sec"],
                    "t30_mib": cp_end["t30_mib"],
                    "end_mib": cp_end["end_mib"],
                },
            ]
            g = br.compute_g_metrics(checkpoints, requested_count=count, requested_g_idle_sec=5)
            self.assertFalse(g["g_formal_valid"])
            self.assertIsNone(g["g10_30s_mib"])
            self.assertIsNone(g["g100_30s_mib"])
            self.assertIsNone(g["g_formal_delta_mib"])
            self.assertIsNotNone(g["g_diagnostic"])
            self.assertEqual(g["g_diagnostic"]["from_index"], 10)
            self.assertEqual(g["g_diagnostic"]["to_index"], count)
            self.assertAlmostEqual(g["g_diagnostic"]["delta_mib"], 0.2, places=3)

    def test_g_100_30s_produces_formal_g_and_101_does_not_substitute(self) -> None:
        cp10 = br.summarize_idle_series(make_samples(33, 30.0), 30)
        cp100 = br.summarize_idle_series(make_samples(33, 30.5), 30)
        checkpoints = [
            {"capture_index": 10, "requested_wait_sec": 30, "actual_wait_sec": 33.0, "t30_mib": cp10["t30_mib"], "end_mib": cp10["end_mib"]},
            {"capture_index": 100, "requested_wait_sec": 30, "actual_wait_sec": 33.0, "t30_mib": cp100["t30_mib"], "end_mib": cp100["end_mib"]},
        ]
        g100 = br.compute_g_metrics(checkpoints, requested_count=100, requested_g_idle_sec=30)
        self.assertTrue(g100["g_formal_valid"])
        self.assertEqual(g100["g10_30s_mib"], 30.0)
        self.assertEqual(g100["g100_30s_mib"], 30.5)
        self.assertEqual(g100["g_formal_delta_mib"], 0.5)

        # 101-capture warm run must not substitute 101st capture for formal G100
        checkpoints_101 = [
            {"capture_index": 10, "requested_wait_sec": 30, "actual_wait_sec": 33.0, "t30_mib": 30.0, "end_mib": 30.0},
            {"capture_index": 101, "requested_wait_sec": 30, "actual_wait_sec": 33.0, "t30_mib": 30.6, "end_mib": 30.6},
        ]
        g101 = br.compute_g_metrics(checkpoints_101, requested_count=101, requested_g_idle_sec=30)
        self.assertFalse(g101["g_formal_valid"])
        self.assertIsNone(g101["g100_30s_mib"])
        self.assertIsNone(g101["g_formal_delta_mib"])

    def test_extract_capture_timings_handles_missing_t7_swapped_order_and_stale_t6(self) -> None:
        ms = 1_000_000
        events = [
            # Req 1: normal request, followed by an injected stale T6 after T8.destroyed!
            {"ts_ns": 100 * ms, "pid": 1, "req": 1, "ev": "T0.trigger", "detail": "global_hotkey"},
            {"ts_ns": 101 * ms, "pid": 1, "req": 1, "ev": "T1.start_capture"},
            {"ts_ns": 140 * ms, "pid": 1, "req": 1, "ev": "T5.focus_end"},
            {"ts_ns": 150 * ms, "pid": 1, "req": 1, "ev": "T6.first_paint_end"},
            {"ts_ns": 160 * ms, "pid": 1, "req": 1, "ev": "T7.selection_confirmed"},
            {"ts_ns": 163 * ms, "pid": 1, "req": 1, "ev": "T7.toolbar_visible"},
            {"ts_ns": 170 * ms, "pid": 1, "req": 1, "ev": "T8.destroyed"},
            {"ts_ns": 190 * ms, "pid": 1, "req": 1, "ev": "T6.first_paint_end"},  # stale T6!
            # Req 2: missing T7.toolbar_visible (must NOT borrow Req 1's or Req 3's T7)
            {"ts_ns": 300 * ms, "pid": 1, "req": 2, "ev": "T0.trigger", "detail": "perf_cmd"},
            {"ts_ns": 301 * ms, "pid": 1, "req": 2, "ev": "T1.start_capture"},
            {"ts_ns": 345 * ms, "pid": 1, "req": 2, "ev": "T6.first_paint_end"},
            {"ts_ns": 355 * ms, "pid": 1, "req": 2, "ev": "T7.selection_confirmed"},
            {"ts_ns": 370 * ms, "pid": 1, "req": 2, "ev": "T8.destroyed"},
            # Req 3: swapped callback order (T3.shot_end < T3.shot_begin)
            {"ts_ns": 500 * ms, "pid": 1, "req": 3, "ev": "T0.trigger", "detail": "perf_cmd"},
            {"ts_ns": 501 * ms, "pid": 1, "req": 3, "ev": "T1.start_capture"},
            {"ts_ns": 530 * ms, "pid": 1, "req": 3, "ev": "T3.shot_begin"},
            {"ts_ns": 520 * ms, "pid": 1, "req": 3, "ev": "T3.shot_end"},
            {"ts_ns": 550 * ms, "pid": 1, "req": 3, "ev": "T6.first_paint_end"},
            {"ts_ns": 560 * ms, "pid": 1, "req": 3, "ev": "T7.selection_confirmed"},
            {"ts_ns": 562 * ms, "pid": 1, "req": 3, "ev": "T7.toolbar_visible"},
            {"ts_ns": 570 * ms, "pid": 1, "req": 3, "ev": "T8.destroyed"},
        ]
        parsed = br.extract_capture_timings(events, expect_toolbar=True)
        rows = {r["req"]: r for r in parsed["rows"]}
        self.assertEqual(len(rows), 3)

        # Req 1 stays ok with original T6=150ms (50ms), stale T6 recorded as anomaly not overwriting T6
        self.assertEqual(rows[1]["status"], "ok")
        self.assertEqual(rows[1]["t6_minus_t0_ms"], 50.0)
        self.assertEqual(rows[1]["l2_toolbar_ms"], 3.0)
        self.assertIn("stale_t6", rows[1]["anomalies"])
        self.assertEqual(rows[1]["trigger_source"], "global_hotkey")

        # Req 2 fails due to missing T7 and does not have l2_toolbar_ms
        self.assertEqual(rows[2]["status"], "failed")
        self.assertEqual(rows[2]["failure_reason"], "missing_t7")
        self.assertNotIn("l2_toolbar_ms", rows[2])

        # Req 3 fails due to swapped callback order
        self.assertEqual(rows[3]["status"], "failed")
        self.assertEqual(rows[3]["failure_reason"], "out_of_order")
        self.assertNotIn("shot_ms", rows[3])

    def test_ab_compare_rejects_mismatched_params(self) -> None:
        a = {"params": {"scenario": "m0", "l0_runs": 20, "l1_count": 100, "idle_sec": 15, "g_idle_sec": 30}}
        b = {"params": {"scenario": "m0", "l0_runs": 20, "l1_count": 100, "idle_sec": 180, "g_idle_sec": 30}}
        with self.assertRaises(ValueError):
            ab_compare.validate_comparable(a, b)


if __name__ == "__main__":
    unittest.main()
