#!/usr/bin/env python3
"""Reproducible macOS performance & memory benchmark harness for Zi-Snap.

Measures real signed ZiSnap.app processes using macOS proc_pid_rusage
(phys_footprint, peak, CPU, wakeups), vmmap/heap/leaks snapshots, and ZiSnap's
opt-in PerfTrace JSONL stream (ZISNAP_PERF_LOG). Never logs user clipboard/screen
contents, filenames, window titles, or secrets.
"""

from __future__ import annotations

import argparse
import ctypes
import hashlib
import json
import os
import platform
import shutil
import socket
import statistics
import subprocess
import tempfile
import time
from pathlib import Path
from typing import Any

MIB = 1048576.0
RUSAGE_INFO_V4 = 4
NOT_COLLECTED = "未采集"
FIXED_TIMEPOINTS_S = (0, 2, 5, 20, 30, 60, 180)


class RusageInfoV4(ctypes.Structure):
    _fields_ = [
        ("ri_uuid", ctypes.c_uint8 * 16),
        ("ri_user_time", ctypes.c_uint64),
        ("ri_system_time", ctypes.c_uint64),
        ("ri_pkg_idle_wkups", ctypes.c_uint64),
        ("ri_interrupt_wkups", ctypes.c_uint64),
        ("ri_pageins", ctypes.c_uint64),
        ("ri_wired_size", ctypes.c_uint64),
        ("ri_resident_size", ctypes.c_uint64),
        ("ri_phys_footprint", ctypes.c_uint64),
        ("ri_proc_start_abstime", ctypes.c_uint64),
        ("ri_proc_exit_abstime", ctypes.c_uint64),
        ("ri_child_user_time", ctypes.c_uint64),
        ("ri_child_system_time", ctypes.c_uint64),
        ("ri_child_pkg_idle_wkups", ctypes.c_uint64),
        ("ri_child_interrupt_wkups", ctypes.c_uint64),
        ("ri_child_pageins", ctypes.c_uint64),
        ("ri_child_elapsed_abstime", ctypes.c_uint64),
        ("ri_diskio_bytesread", ctypes.c_uint64),
        ("ri_diskio_byteswritten", ctypes.c_uint64),
        ("ri_cpu_time_qos_default", ctypes.c_uint64),
        ("ri_cpu_time_qos_maintenance", ctypes.c_uint64),
        ("ri_cpu_time_qos_background", ctypes.c_uint64),
        ("ri_cpu_time_qos_utility", ctypes.c_uint64),
        ("ri_cpu_time_qos_legacy", ctypes.c_uint64),
        ("ri_cpu_time_qos_user_initiated", ctypes.c_uint64),
        ("ri_cpu_time_qos_user_interactive", ctypes.c_uint64),
        ("ri_billed_system_time", ctypes.c_uint64),
        ("ri_serviced_system_time", ctypes.c_uint64),
        ("ri_logical_writes", ctypes.c_uint64),
        ("ri_lifetime_max_phys_footprint", ctypes.c_uint64),
        ("ri_instructions", ctypes.c_uint64),
        ("ri_cycles", ctypes.c_uint64),
        ("ri_billed_energy", ctypes.c_uint64),
        ("ri_serviced_energy", ctypes.c_uint64),
        ("ri_interval_max_phys_footprint", ctypes.c_uint64),
        ("ri_runnable_time", ctypes.c_uint64),
    ]


_libsystem: ctypes.CDLL | None = None
if platform.system() == "Darwin":
    _libsystem = ctypes.CDLL("/usr/lib/libSystem.B.dylib")
    _libsystem.proc_pid_rusage.argtypes = [ctypes.c_int, ctypes.c_int, ctypes.c_void_p]
    _libsystem.proc_pid_rusage.restype = ctypes.c_int
    _libsystem.proc_pidpath.argtypes = [ctypes.c_int, ctypes.c_void_p, ctypes.c_uint32]
    _libsystem.proc_pidpath.restype = ctypes.c_int


def monotonic_ns() -> int:
    if hasattr(time, "CLOCK_UPTIME_RAW"):
        return time.clock_gettime_ns(time.CLOCK_UPTIME_RAW)
    return time.monotonic_ns()


def pid_executable_path(pid: int) -> str | None:
    if _libsystem is None or pid <= 0:
        return None
    buf = ctypes.create_string_buffer(4096)
    n = _libsystem.proc_pidpath(pid, buf, len(buf))
    if n <= 0:
        return None
    return buf.value.decode("utf-8", errors="replace")


def pid_alive(pid: int) -> bool:
    if pid <= 0:
        return False
    try:
        os.kill(pid, 0)
        return True
    except ProcessLookupError:
        return False
    except PermissionError:
        return True


def instance_socket_path(data_dir: Path) -> Path:
    lock_dir = os.path.normpath(str(data_dir / "lock"))
    user = os.environ.get("USER") or os.environ.get("USERNAME") or ""
    h = hashlib.sha256(f"io.github.zhang1253778.zisnap|{user}|{lock_dir}".encode("utf-8")).hexdigest()[:16]
    return Path(tempfile.gettempdir()) / f"zisnap-{h}"


def send_perf_cmd(data_dir: Path, cmd: str, timeout: float = 2.0) -> int:
    sock_path = instance_socket_path(data_dir)
    ts = monotonic_ns()
    deadline = time.monotonic() + timeout
    while True:
        try:
            with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as s:
                s.settimeout(1.0)
                s.connect(str(sock_path))
                s.sendall(cmd.encode("utf-8"))
                return ts
        except OSError:
            if time.monotonic() >= deadline:
                raise
            time.sleep(0.02)


def sample_rusage(pid: int) -> dict[str, Any] | None:
    if _libsystem is None:
        return None
    ri = RusageInfoV4()
    if _libsystem.proc_pid_rusage(pid, RUSAGE_INFO_V4, ctypes.byref(ri)) != 0:
        return None
    return {
        "ts_ns": monotonic_ns(),
        "phys_footprint_mib": round(ri.ri_phys_footprint / MIB, 3),
        "peak_phys_footprint_mib": round(ri.ri_lifetime_max_phys_footprint / MIB, 3),
        "resident_mib": round(ri.ri_resident_size / MIB, 3),
        "user_time_ms": round(ri.ri_user_time / 1e6, 3),
        "system_time_ms": round(ri.ri_system_time / 1e6, 3),
        "pkg_idle_wkups": ri.ri_pkg_idle_wkups,
        "interrupt_wkups": ri.ri_interrupt_wkups,
    }


def thread_count(pid: int) -> int:
    try:
        out = subprocess.check_output(["ps", "-M", "-p", str(pid)], text=True, stderr=subprocess.DEVNULL)
        return max(0, len(out.strip().splitlines()) - 1)
    except Exception:
        return -1


def collect_env_metadata(app_path: Path) -> dict[str, Any]:
    binary = app_path / "Contents" / "MacOS" / app_path.stem
    if not binary.exists():
        binary = app_path / "Contents" / "MacOS" / "ZiSnap"
    uuid_out = subprocess.check_output(["dwarfdump", "--uuid", str(binary)], text=True).strip()
    sign_ok = subprocess.run(["codesign", "--verify", str(app_path)], capture_output=True).returncode == 0
    sw = subprocess.check_output(["sw_vers"], text=True).strip()
    displays = subprocess.check_output(["system_profiler", "SPDisplaysDataType"], text=True)
    disp_lines = [
        line.strip()
        for line in displays.splitlines()
        if any(k in line for k in ("Display Type:", "Resolution:", "UI Looks like:", "Main Display:", "Refresh Rate:"))
    ]
    git_head = subprocess.check_output(["git", "rev-parse", "HEAD"], text=True).strip()
    git_dirty = bool(subprocess.check_output(["git", "status", "--porcelain"], text=True).strip())
    build_config = "unknown"
    cmake_cache = app_path.parent / "CMakeCache.txt"
    if cmake_cache.exists():
        for line in cmake_cache.read_text(encoding="utf-8", errors="replace").splitlines():
            if line.startswith("CMAKE_BUILD_TYPE:"):
                build_config = line.split("=", 1)[1].strip()
                break
    return {
        "timestamp": time.strftime("%Y-%m-%dT%H:%M:%S%z"),
        "app_path": str(app_path),
        "binary_path": str(binary),
        "binary_uuid": uuid_out,
        "build_config": build_config,
        "codesign_valid": sign_ok,
        "macos": sw,
        "arch": platform.machine(),
        "displays": disp_lines,
        "git_head": git_head,
        "git_dirty": git_dirty,
    }


def read_trace_events(trace_path: Path) -> list[dict[str, Any]]:
    if not trace_path.exists():
        return []
    events = []
    for line in trace_path.read_text(encoding="utf-8", errors="replace").splitlines():
        line = line.strip()
        if not line:
            continue
        try:
            events.append(json.loads(line))
        except json.JSONDecodeError:
            pass
    return events


def wait_for_event(
    trace_path: Path,
    event_name: str,
    min_count: int = 1,
    timeout: float = 10.0,
    req: int | None = None,
) -> list[dict[str, Any]]:
    deadline = time.monotonic() + timeout
    while True:
        evs = [
            e
            for e in read_trace_events(trace_path)
            if e.get("ev") == event_name and (req is None or e.get("req") == req)
        ]
        if len(evs) >= min_count:
            return evs
        if time.monotonic() >= deadline:
            return evs
        time.sleep(0.01)


def wait_for_new_request(trace_path: Path, prev_max_req: int, timeout: float = 5.0) -> int | None:
    deadline = time.monotonic() + timeout
    while True:
        for e in read_trace_events(trace_path):
            r = e.get("req")
            if isinstance(r, int) and r > prev_max_req and e.get("ev") == "T1.start_capture":
                return r
        if time.monotonic() >= deadline:
            return None
        time.sleep(0.005)


def percentile(values: list[float], p: float) -> float:
    if not values:
        return 0.0
    s = sorted(values)
    idx = (len(s) - 1) * (p / 100.0)
    lo = int(idx)
    hi = min(lo + 1, len(s) - 1)
    frac = idx - lo
    return round(s[lo] + (s[hi] - s[lo]) * frac, 2)


def summarize_ms(values: list[float]) -> dict[str, Any]:
    if not values:
        return {"count": 0}
    return {
        "count": len(values),
        "min": round(min(values), 2),
        "p50": percentile(values, 50),
        "p95": percentile(values, 95),
        "max": round(max(values), 2),
        "mean": round(statistics.mean(values), 2),
    }


def window_median(samples: list[dict[str, Any]], target_sec: float, half_window: float = 2.5) -> float | None:
    """Return median phys_footprint_mib around target_sec ONLY if series actually covers target_sec."""
    if not samples:
        return None
    max_elapsed = max(s["elapsed_s"] for s in samples)
    min_elapsed = min(s["elapsed_s"] for s in samples)
    # Guard: never substitute an earlier/later endpoint for an unmeasured fixed timestamp.
    if target_sec > 0.0 and max_elapsed < (target_sec - half_window):
        return None
    if target_sec < min_elapsed - half_window:
        return None
    vals = [s["phys_footprint_mib"] for s in samples if abs(s["elapsed_s"] - target_sec) <= half_window]
    if not vals:
        return None
    return round(statistics.median(vals), 3)


def fixed_timepoint_metrics(samples: list[dict[str, Any]], prefix: str = "") -> dict[str, float | None]:
    """Compute exact 0/2/5/20/30/60/180s metrics; missing timepoints are strictly None."""
    out: dict[str, float | None] = {}
    for sec in FIXED_TIMEPOINTS_S:
        half = 1.0 if sec <= 2 else (1.5 if sec <= 5 else 2.5)
        out[f"{prefix}t{sec}_mib"] = window_median(samples, float(sec), half)
    return out


def summarize_idle_series(
    samples: list[dict[str, Any]],
    requested_idle_sec: int,
    prefix: str = "",
) -> dict[str, Any]:
    """Pure summarization of an idle memory time series (deterministically unit-testable)."""
    fixed = fixed_timepoint_metrics(samples, prefix=prefix)
    actual_idle_sec = round(max((s["elapsed_s"] for s in samples), default=0.0), 2)
    end_target = min(float(requested_idle_sec), actual_idle_sec) if samples else 0.0
    end_mib = window_median(samples, end_target, 2.5) if samples else None
    if end_mib is None and samples:
        end_mib = samples[-1]["phys_footprint_mib"]

    first_30 = next((s for s in samples if s["elapsed_s"] >= 30.0), None)
    last_s = samples[-1] if samples else None
    idle_cpu_pct = None
    idle_wkups_per_s = None
    if (
        first_30
        and last_s
        and last_s["elapsed_s"] > first_30["elapsed_s"]
        and "user_time_ms" in first_30
        and "user_time_ms" in last_s
    ):
        dt = last_s["elapsed_s"] - first_30["elapsed_s"]
        dcpu_ms = (last_s["user_time_ms"] + last_s["system_time_ms"]) - (
            first_30["user_time_ms"] + first_30["system_time_ms"]
        )
        idle_cpu_pct = round((dcpu_ms / (dt * 1000.0)) * 100.0, 3)
        dwk = (last_s["pkg_idle_wkups"] + last_s["interrupt_wkups"]) - (
            first_30["pkg_idle_wkups"] + first_30["interrupt_wkups"]
        )
        idle_wkups_per_s = round(dwk / dt, 3)

    formal_complete = requested_idle_sec >= 180 and fixed.get(f"{prefix}t180_mib") is not None
    res: dict[str, Any] = {
        "mode": "formal" if formal_complete else "quick_diagnostic",
        "requested_idle_sec": requested_idle_sec,
        "actual_idle_sec": actual_idle_sec,
        "sample_count": len(samples),
        f"{prefix}end_mib": end_mib,
        "idle_cpu_pct": idle_cpu_pct,
        "idle_wakeups_per_s": idle_wkups_per_s,
    }
    res.update(fixed)
    return res


def compute_g_metrics(
    checkpoints: list[dict[str, Any]],
    requested_count: int,
    requested_g_idle_sec: int,
) -> dict[str, Any]:
    """Compute formal G (ONLY exact 10th & 100th captures each waited >=30s on a 100-capture run)
    plus explicit diagnostic G metadata for non-formal runs."""
    by_idx = {cp["capture_index"]: cp for cp in checkpoints}

    def formal_30s(idx: int) -> float | None:
        cp = by_idx.get(idx)
        if not cp:
            return None
        if cp.get("requested_wait_sec", 0) < 30:
            return None
        return cp.get("t30_mib")

    g10_30s = formal_30s(10)
    g100_30s = formal_30s(100) if requested_count == 100 else None
    g_formal_delta = (
        round(g100_30s - g10_30s, 3)
        if (requested_count == 100 and g10_30s is not None and g100_30s is not None)
        else None
    )

    g_diagnostic = None
    if len(checkpoints) >= 2:
        first_cp = checkpoints[0]
        last_cp = checkpoints[-1]
        if first_cp.get("end_mib") is not None and last_cp.get("end_mib") is not None:
            g_diagnostic = {
                "from_index": first_cp["capture_index"],
                "to_index": last_cp["capture_index"],
                "wait_sec": requested_g_idle_sec,
                "from_mib": first_cp["end_mib"],
                "to_mib": last_cp["end_mib"],
                "delta_mib": round(last_cp["end_mib"] - first_cp["end_mib"], 3),
            }

    return {
        "g_formal_valid": g_formal_delta is not None,
        "g10_30s_mib": g10_30s,
        "g100_30s_mib": g100_30s,
        "g_formal_delta_mib": g_formal_delta,
        "g_diagnostic": g_diagnostic,
        "checkpoints": checkpoints,
    }


def extract_capture_timings(
    events: list[dict[str, Any]],
    *,
    expect_toolbar: bool = False,
) -> dict[str, Any]:
    """Parse PerfTrace JSONL events into per-request timing rows with strict anomaly detection.

    Guarantees:
    - Each request yields at most one canonical row with status 'ok' or 'failed'.
    - Missing T7, swapped callback order, or stale T6 never cross-contaminates another request.
    - Matches T0 by explicit `req` first; falls back to legacy 500ms window ONLY for unindexed
      legacy `T0.hotkey_callback` events without consuming the same T0 twice.
    """
    legacy_t0s: list[tuple[int, str]] = []
    by_req: dict[int, list[dict[str, Any]]] = {}
    orphan_events: list[dict[str, Any]] = []

    for e in events:
        ev = e.get("ev", "")
        req = e.get("req")
        if ev in ("T0.hotkey_callback", "T0.trigger") and not req:
            legacy_t0s.append((int(e["ts_ns"]), str(e.get("detail") or "legacy")))
            continue
        if isinstance(req, int) and req > 0:
            by_req.setdefault(req, []).append(e)
        elif ev.startswith(("T1.", "T2.", "T3.", "T4.", "T5.", "T6.", "T7.", "T8.")):
            orphan_events.append(e)

    used_legacy_t0: set[int] = set()
    rows: list[dict[str, Any]] = []
    failure_counts: dict[str, int] = {}

    for req in sorted(by_req):
        evs = by_req[req]
        first_ts: dict[str, int] = {}
        first_val: dict[str, Any] = {}
        first_detail: dict[str, str] = {}
        anomalies: list[str] = []
        closed_seen = False

        for e in evs:
            ev = e.get("ev", "")
            ts = int(e.get("ts_ns", 0))
            if ev == "capture.stale_callback":
                anomalies.append("generation_mismatch")
                continue
            if ev in ("T8.close_begin", "T8.destroyed"):
                closed_seen = True
            if ev == "T6.first_paint_end" and (closed_seen or "T6.first_paint_end" in first_ts):
                anomalies.append("stale_t6")
                continue
            if ev not in first_ts:
                first_ts[ev] = ts
                if "val" in e:
                    first_val[ev] = e["val"]
                if "detail" in e:
                    first_detail[ev] = str(e["detail"])
            else:
                # Duplicate phase event (e.g. cache retry T2/T3) is allowed for retryable stages,
                # record explicitly as retry metadata; flag duplicate terminal events.
                if ev in ("T1.start_capture", "T6.first_paint_end", "T8.destroyed"):
                    anomalies.append(f"duplicate_{ev}")

        t1 = first_ts.get("T1.start_capture")
        t6 = first_ts.get("T6.first_paint_end")
        row: dict[str, Any] = {"req": req, "anomalies": anomalies}

        # Match T0
        t0: int | None = None
        t0_source: str | None = None
        t0_match_mode = "none"
        if "T0.trigger" in first_ts:
            t0 = first_ts["T0.trigger"]
            t0_source = first_detail.get("T0.trigger", "unknown")
            t0_match_mode = "req"
        elif "T0.hotkey_callback" in first_ts:
            t0 = first_ts["T0.hotkey_callback"]
            t0_source = first_detail.get("T0.hotkey_callback", "unknown")
            t0_match_mode = "req"
        elif t1 is not None:
            best_idx = None
            for idx, (hk_ts, src) in enumerate(legacy_t0s):
                if idx in used_legacy_t0:
                    continue
                if 0 <= (t1 - hk_ts) <= 500_000_000:
                    best_idx = idx
            if best_idx is not None:
                used_legacy_t0.add(best_idx)
                t0, t0_source = legacy_t0s[best_idx]
                t0_match_mode = "legacy_window"

        row["trigger_source"] = t0_source or first_detail.get("T1.start_capture", "unknown")
        row["t0_match_mode"] = t0_match_mode

        # Validate ordering
        ordered_pairs = (
            ("T1.start_capture", "T6.first_paint_end"),
            ("T2.windows_begin", "T2.windows_end"),
            ("T2.shareable_begin", "T2.shareable_end"),
            ("T3.shot_begin", "T3.shot_end"),
            ("T4.from_cgimage_begin", "T4.from_cgimage_end"),
            ("T4.main_queue_enqueue", "T4.main_queue_run"),
            ("T5.open_begin", "T5.construct_end"),
            ("T5.construct_end", "T5.enable_tools_end"),
            ("T5.enable_tools_end", "T5.show_end"),
            ("T5.show_end", "T5.focus_end"),
            ("T5.focus_end", "T6.first_paint_end"),
            ("T7.selection_confirmed", "T7.toolbar_visible"),
            ("T7.toolbar_visible", "T7.toolbar_first_paint"),
        )
        for a, c in ordered_pairs:
            if a in first_ts and c in first_ts and first_ts[c] < first_ts[a]:
                anomalies.append(f"out_of_order:{a}>{c}")

        # Determine request status
        failure_reason: str | None = None
        if t1 is None:
            failure_reason = "missing_t1"
        elif t6 is None:
            failure_reason = "missing_t6"
        elif any(a.startswith("out_of_order:") for a in anomalies):
            failure_reason = "out_of_order"
        elif "generation_mismatch" in anomalies:
            failure_reason = "generation_mismatch"
        elif expect_toolbar and ("T7.selection_confirmed" not in first_ts or "T7.toolbar_visible" not in first_ts):
            failure_reason = "missing_t7"

        if t1 is not None and t6 is not None and t6 >= t1:
            row["t6_minus_t1_ms"] = round((t6 - t1) / 1e6, 2)
            if t0 is not None and t6 >= t0:
                row["t6_minus_t0_ms"] = round((t6 - t0) / 1e6, 2)
                row["t1_minus_t0_ms"] = round((t1 - t0) / 1e6, 2)

        stage_defs = (
            ("shareable_ms", "T2.shareable_begin", "T2.shareable_end"),
            ("filter_ms", "T2.shareable_end", "T2.filter_end"),
            ("windows_ms", "T2.windows_begin", "T2.windows_end"),
            ("shot_ms", "T3.shot_begin", "T3.shot_end"),
            ("from_cgimage_ms", "T4.from_cgimage_begin", "T4.from_cgimage_end"),
            ("main_queue_wait_ms", "T4.main_queue_enqueue", "T4.main_queue_run"),
            ("overlay_construct_ms", "T5.open_begin", "T5.construct_end"),
            ("enable_tools_ms", "T5.construct_end", "T5.enable_tools_end"),
            ("show_ms", "T5.enable_tools_end", "T5.show_end"),
            ("pre_show_ms", "T5.enable_tools_end", "T5.before_show"),
            ("qt_show_ms", "T5.before_show", "T5.show_end"),
            ("focus_ms", "T5.show_end", "T5.focus_end"),
            ("paint_wait_ms", "T5.focus_end", "T6.first_paint_begin"),
            ("paint_exec_ms", "T6.first_paint_begin", "T6.first_paint_end"),
            ("first_paint_after_focus_ms", "T5.focus_end", "T6.first_paint_end"),
            ("l2_toolbar_ms", "T7.selection_confirmed", "T7.toolbar_visible"),
            ("l2_toolbar_paint_ms", "T7.selection_confirmed", "T7.toolbar_first_paint"),
            ("l2_first_action_ms", "T7.selection_confirmed", "T7.first_tool_action"),
            ("l2_first_effective_ms", "T7.selection_confirmed", "T7.first_tool_effective"),
        )
        for key, a, c in stage_defs:
            if a in first_ts and c in first_ts and first_ts[c] >= first_ts[a]:
                row[key] = round((first_ts[c] - first_ts[a]) / 1e6, 2)

        for key, field in (
            ("canvas_popovers_ms", "T5.canvas_popovers_us"),
            ("toolbar_ms", "T5.toolbar_us"),
            ("shortcuts_ms", "T5.shortcuts_us"),
        ):
            if field in first_val:
                row[key] = round(float(first_val[field]) / 1000.0, 2)

        if "T2.shareable_begin" in first_detail:
            row["shareable_cache"] = first_detail["T2.shareable_begin"]
        row["has_t6"] = t6 is not None
        row["has_t7_selection"] = "T7.selection_confirmed" in first_ts
        row["has_t7_toolbar"] = "T7.toolbar_visible" in first_ts
        row["has_t8_destroyed"] = "T8.destroyed" in first_ts
        row["status"] = "failed" if failure_reason else "ok"
        if failure_reason:
            row["failure_reason"] = failure_reason
            failure_counts[failure_reason] = failure_counts.get(failure_reason, 0) + 1
        rows.append(row)

    ok_rows = [r for r in rows if r["status"] == "ok"]
    failed_rows = [r for r in rows if r["status"] != "ok"]
    return {
        "rows": rows,
        "ok_rows": ok_rows,
        "failed_rows": failed_rows,
        "failure_counts": failure_counts,
        "orphan_event_count": len(orphan_events),
    }


def launch_zisnap(app_path: Path, data_dir: Path, trace_path: Path) -> int:
    if trace_path.exists():
        trace_path.unlink()
    cmd = [
        "open",
        "-n",
        "--env",
        f"ZISNAP_TEST_DATA_DIR={data_dir}",
        "--env",
        f"ZISNAP_PERF_LOG={trace_path}",
        str(app_path),
    ]
    subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    evs = wait_for_event(trace_path, "startup.event_loop_ready_us", 1, timeout=12.0)
    if not evs:
        raise RuntimeError("ZiSnap did not reach startup.event_loop_ready_us; check single-instance or launch!")
    pid = int(evs[0]["pid"])
    if not pid_alive(pid):
        raise RuntimeError(f"ZiSnap pid {pid} exited early; check single-instance lock!")
    exe = pid_executable_path(pid)
    if exe and str(app_path.resolve()) not in os.path.realpath(exe):
        raise RuntimeError(f"Launched pid {pid} path {exe} does not match expected app {app_path}")
    return pid


def terminate_proc(pid: int, data_dir: Path, expected_app: Path) -> None:
    """Safely terminate ONLY the isolated test process we launched (verified by PID + binary path)."""
    if not pid_alive(pid):
        return
    exe = pid_executable_path(pid)
    if exe and str(expected_app.resolve()) not in os.path.realpath(exe):
        raise RuntimeError(f"Refusing to terminate pid {pid} ({exe}); does not match {expected_app}")
    try:
        send_perf_cmd(data_dir, "perf:quit", timeout=0.5)
        for _ in range(40):
            if not pid_alive(pid):
                return
            time.sleep(0.1)
    except Exception:
        pass
    try:
        os.kill(pid, 15)
        for _ in range(30):
            if not pid_alive(pid):
                return
            time.sleep(0.1)
        os.kill(pid, 9)
    except ProcessLookupError:
        pass


def snapshot_vmmap_heap(pid: int, out_dir: Path, label: str, include_leaks: bool = False) -> None:
    cmds = [
        ("vmmap", ["vmmap", "-summary", str(pid)]),
        ("heap", ["heap", "-s", str(pid)]),
    ]
    if include_leaks:
        cmds.append(("leaks", ["leaks", "--noContent", str(pid)]))
    for tool, args in cmds:
        res = subprocess.run(args, capture_output=True, text=True)
        (out_dir / f"{label}_{tool}.txt").write_text(res.stdout + res.stderr, encoding="utf-8")


def extract_startup_timings(events: list[dict[str, Any]]) -> dict[str, float]:
    out: dict[str, float] = {}
    for e in events:
        ev = e.get("ev", "")
        if ev.startswith("startup.") and "val" in e:
            out[ev.removesuffix("_us") + "_ms"] = round(e["val"] / 1000.0, 2)
    return out


def verify_macos_pasteboard(expected_kind: str, expected_file: Path | None = None) -> dict[str, Any]:
    """Verify macOS NSPasteboard contents without logging user clipboard text."""
    script = r'''
import json, sys, subprocess
expected_kind = sys.argv[1]
expected_file = sys.argv[2] if len(sys.argv) > 2 else ""
code = """
#import <AppKit/AppKit.h>
#import <Foundation/Foundation.h>
"""
'''
    # Use osascript / ObjC via python or swift/jxa? Use swift or osascript -l JavaScript (ObjC bridge!)
    jxa = """
ObjC.import('AppKit');
ObjC.import('Foundation');
function run(argv) {
    var pb = $.NSPasteboard.generalPasteboard;
    var types = ObjC.deepUnwrap(pb.types) || [];
    var changeCount = pb.changeCount;
    var hasPng = pb.dataForType($.NSPasteboardTypePNG) && pb.dataForType($.NSPasteboardTypePNG).length > 0;
    var hasTiff = pb.dataForType($.NSPasteboardTypeTIFF) && pb.dataForType($.NSPasteboardTypeTIFF).length > 0;
    var urls = [];
    var classes = $.NSArray.arrayWithObject($.NSURL.class);
    var opts = $.NSDictionary.dictionaryWithObjectForKey($(true), $.NSPasteboardURLReadingFileURLsOnlyKey);
    var objs = pb.readObjectsForClassesOptions(classes, opts);
    if (objs) {
        for (var i = 0; i < objs.count; i++) {
            var u = objs.objectAtIndex(i);
            if (u && u.path) urls.push(ObjC.unwrap(u.path));
        }
    }
    return JSON.stringify({
        changeCount: Number(changeCount),
        hasImage: Boolean(hasPng || hasTiff),
        hasPng: Boolean(hasPng),
        hasTiff: Boolean(hasTiff),
        fileUrlCount: urls.length,
        matchesExpectedFile: argv.length > 0 && argv[0].length > 0 ? urls.indexOf(argv[0]) >= 0 : false,
        typeCount: types.length
    });
}
"""
    args = ["osascript", "-l", "JavaScript", "-e", jxa]
    if expected_file:
        args.append(str(expected_file))
    res = subprocess.run(args, capture_output=True, text=True)
    if res.returncode != 0:
        return {"ok": False, "error": res.stderr.strip()[:200]}
    try:
        info = json.loads(res.stdout.strip())
    except json.JSONDecodeError:
        return {"ok": False, "error": "invalid_json"}
    if expected_kind == "image":
        info["ok"] = bool(info.get("hasImage"))
    elif expected_kind == "file":
        info["ok"] = bool(info.get("matchesExpectedFile"))
    else:
        info["ok"] = True
    return info


def run_m0(app_path: Path, out_dir: Path, idle_sec: int, with_diagnostics: bool) -> dict[str, Any]:
    data_dir = Path(tempfile.mkdtemp(prefix="zisnap_m0_"))
    trace_path = out_dir / "m0_trace.jsonl"
    samples: list[dict[str, Any]] = []
    start_time = time.strftime("%Y-%m-%dT%H:%M:%S%z")
    pid = launch_zisnap(app_path, data_dir, trace_path)
    try:
        time.sleep(0.8)
        before_close = sample_rusage(pid)
        send_perf_cmd(data_dir, "perf:close_settings")
        t0 = time.monotonic()
        while True:
            elapsed = time.monotonic() - t0
            s = sample_rusage(pid)
            if s:
                s["elapsed_s"] = round(elapsed, 2)
                s["threads"] = thread_count(pid)
                samples.append(s)
            if elapsed >= idle_sec + 3.0:
                break
            time.sleep(1.0)
        if with_diagnostics:
            snapshot_vmmap_heap(pid, out_dir, "m0_end", include_leaks=True)
    finally:
        terminate_proc(pid, data_dir, app_path)
        shutil.rmtree(data_dir, ignore_errors=True)

    evs = read_trace_events(trace_path)
    samples_file = out_dir / "m0_samples.jsonl"
    samples_file.write_text("\n".join(json.dumps(s) for s in samples) + "\n", encoding="utf-8")

    series = summarize_idle_series(samples, idle_sec)
    settings_released = any(e.get("ev") == "lifecycle.settings_released" for e in evs)
    last_s = samples[-1] if samples else None
    result: dict[str, Any] = {
        "scenario": "m0",
        "start_time": start_time,
        "pid": pid,
        "startup": extract_startup_timings(evs),
        "before_close_mib": before_close["phys_footprint_mib"] if before_close else None,
        "peak_mib": max((s["peak_phys_footprint_mib"] for s in samples), default=0.0),
        "settings_released": settings_released,
        "end_threads": last_s["threads"] if last_s else -1,
        "samples_file": samples_file.name,
    }
    result.update(series)
    return result


def run_l0(app_path: Path, out_dir: Path, runs: int) -> dict[str, Any]:
    all_rows: list[dict[str, Any]] = []
    run_records: list[dict[str, Any]] = []
    startups: list[dict[str, float]] = []
    failure_reasons: dict[str, int] = {}

    for i in range(runs):
        data_dir = Path(tempfile.mkdtemp(prefix=f"zisnap_l0_{i}_"))
        trace_path = out_dir / f"l0_run_{i:02d}.jsonl"
        pid = -1
        rec: dict[str, Any] = {"run_index": i + 1, "status": "ok", "checks": {}}
        try:
            pid = launch_zisnap(app_path, data_dir, trace_path)
            rec["pid"] = pid
            time.sleep(0.4)
            send_perf_cmd(data_dir, "perf:close_settings")
            time.sleep(0.25)
            input_ts = send_perf_cmd(data_dir, "perf:capture_region")
            req = wait_for_new_request(trace_path, 0, timeout=5.0)
            rec["req"] = req
            if req is None:
                rec["status"] = "failed"
                rec["failure_reason"] = "timeout_t1"
            else:
                paints = wait_for_event(trace_path, "T6.first_paint_end", 1, timeout=5.0, req=req)
                rec["checks"]["t6"] = bool(paints)
                if not paints:
                    rec["status"] = "failed"
                    rec["failure_reason"] = "timeout_t6"
                else:
                    send_perf_cmd(data_dir, "perf:drag_select:220,180,580,420")
                    presses = wait_for_event(trace_path, "T6.first_press", 1, timeout=2.0, req=req)
                    sel_evs = wait_for_event(trace_path, "T7.selection_confirmed", 1, timeout=2.0, req=req)
                    tb_evs = wait_for_event(trace_path, "T7.toolbar_visible", 1, timeout=2.0, req=req)
                    rec["checks"]["first_press"] = bool(presses)
                    rec["checks"]["selection_confirmed"] = bool(sel_evs)
                    rec["checks"]["toolbar_visible"] = bool(tb_evs)

                    send_perf_cmd(data_dir, "perf:cancel_overlay")
                    destroyed = wait_for_event(trace_path, "T8.destroyed", 1, timeout=3.0, req=req)
                    rec["checks"]["destroyed"] = bool(destroyed)

                    evs = read_trace_events(trace_path)
                    startups.append(extract_startup_timings(evs))
                    parsed = extract_capture_timings(evs, expect_toolbar=True)
                    matched = [r for r in parsed["rows"] if r["req"] == req]
                    if not matched:
                        rec["status"] = "failed"
                        rec["failure_reason"] = "missing_parsed_row"
                    else:
                        row = matched[0]
                        row["cmd_to_t6_ms"] = round((paints[0]["ts_ns"] - input_ts) / 1e6, 2)
                        row["run_index"] = i + 1
                        rec["row"] = row
                        if not presses:
                            rec["status"] = "failed"
                            rec["failure_reason"] = "missing_first_press"
                        elif not sel_evs or not tb_evs:
                            rec["status"] = "failed"
                            rec["failure_reason"] = "missing_toolbar"
                        elif not destroyed:
                            rec["status"] = "failed"
                            rec["failure_reason"] = "timeout_destroyed"
                        elif row["status"] != "ok":
                            rec["status"] = "failed"
                            rec["failure_reason"] = row.get("failure_reason", "parse_error")
                        else:
                            all_rows.append(row)
        except Exception as exc:
            rec["status"] = "failed"
            rec["failure_reason"] = f"exception:{type(exc).__name__}"
        finally:
            if pid > 0:
                terminate_proc(pid, data_dir, app_path)
            shutil.rmtree(data_dir, ignore_errors=True)
            time.sleep(0.15)

        if rec["status"] != "ok":
            reason = rec.get("failure_reason", "unknown")
            failure_reasons[reason] = failure_reasons.get(reason, 0) + 1
        run_records.append(rec)

    (out_dir / "l0_rows.json").write_text(json.dumps(run_records, indent=2, ensure_ascii=False), encoding="utf-8")
    failures = sum(1 for r in run_records if r["status"] != "ok")
    summary: dict[str, Any] = {
        "scenario": "l0",
        "mode": "formal" if runs >= 20 else "quick_diagnostic",
        "metric_scope": "internal_proxy_cmd_to_first_paint",
        "requested_runs": runs,
        "completed_runs": len(all_rows),
        "failures": failures,
        "failure_rate": round(failures / runs, 4) if runs else 0.0,
        "failure_reasons": failure_reasons,
    }
    for k in (
        "t6_minus_t0_ms",
        "cmd_to_t6_ms",
        "shareable_ms",
        "filter_ms",
        "windows_ms",
        "shot_ms",
        "from_cgimage_ms",
        "main_queue_wait_ms",
        "overlay_construct_ms",
        "canvas_popovers_ms",
        "toolbar_ms",
        "shortcuts_ms",
        "enable_tools_ms",
        "pre_show_ms",
        "qt_show_ms",
        "show_ms",
        "focus_ms",
        "paint_wait_ms",
        "paint_exec_ms",
        "first_paint_after_focus_ms",
        "l2_toolbar_ms",
        "l2_toolbar_paint_ms",
    ):
        summary[k] = summarize_ms([r[k] for r in all_rows if k in r])
    return summary


def run_l1_m1_g(
    app_path: Path,
    out_dir: Path,
    count: int,
    g_idle_sec: int,
    m1_idle_sec: int,
    with_diagnostics: bool,
) -> dict[str, Any]:
    data_dir = Path(tempfile.mkdtemp(prefix="zisnap_l1_"))
    trace_path = out_dir / "l1_m1_g_trace.jsonl"
    start_time = time.strftime("%Y-%m-%dT%H:%M:%S%z")
    pid = launch_zisnap(app_path, data_dir, trace_path)
    step_failures: dict[str, int] = {}
    checkpoints: list[dict[str, Any]] = []
    m1_samples: list[dict[str, Any]] = []
    pre_mem = None
    op_peak = 0.0
    settings_released = False
    completed_steps = 0
    prev_req = 0

    def sample_checkpoint(capture_index: int, wait_sec: int, diag_label: str | None = None) -> dict[str, Any]:
        cp_samples: list[dict[str, Any]] = []
        t_cp = time.monotonic()
        diag_taken = False
        while True:
            elapsed = time.monotonic() - t_cp
            s = sample_rusage(pid)
            if s:
                s["elapsed_s"] = round(elapsed, 2)
                cp_samples.append(s)
            if with_diagnostics and diag_label and not diag_taken and elapsed >= wait_sec:
                snapshot_vmmap_heap(pid, out_dir, diag_label)
                diag_taken = True
            if elapsed >= wait_sec + 3.0:
                break
            time.sleep(1.0)
        cp_summary = summarize_idle_series(cp_samples, wait_sec)
        return {
            "capture_index": capture_index,
            "requested_wait_sec": wait_sec,
            "actual_wait_sec": cp_summary["actual_idle_sec"],
            "sample_count": cp_summary["sample_count"],
            "t5_mib": cp_summary["t5_mib"],
            "t30_mib": cp_summary["t30_mib"],
            "end_mib": cp_summary["end_mib"],
        }

    try:
        time.sleep(0.6)
        send_perf_cmd(data_dir, "perf:close_settings")
        rel_evs = wait_for_event(trace_path, "lifecycle.settings_released", 1, timeout=26.0)
        settings_released = bool(rel_evs)
        time.sleep(2.0)
        pre_mem = sample_rusage(pid)

        for i in range(1, count + 1):
            if not pid_alive(pid):
                step_failures["process_exit"] = step_failures.get("process_exit", 0) + 1
                break
            send_perf_cmd(data_dir, "perf:capture_region")
            req = wait_for_new_request(trace_path, prev_req, timeout=5.0)
            if req is None:
                step_failures["timeout_t1"] = step_failures.get("timeout_t1", 0) + 1
                send_perf_cmd(data_dir, "perf:cancel_overlay")
                time.sleep(0.1)
                continue
            prev_req = req
            paints = wait_for_event(trace_path, "T6.first_paint_end", 1, timeout=5.0, req=req)
            if not paints:
                step_failures["timeout_t6"] = step_failures.get("timeout_t6", 0) + 1
                send_perf_cmd(data_dir, "perf:cancel_overlay")
                wait_for_event(trace_path, "T8.destroyed", 1, timeout=2.0, req=req)
                time.sleep(0.05)
                continue
            s = sample_rusage(pid)
            if s:
                op_peak = max(op_peak, s["phys_footprint_mib"])
            time.sleep(0.02)
            send_perf_cmd(data_dir, "perf:cancel_overlay")
            destroyed = wait_for_event(trace_path, "T8.destroyed", 1, timeout=3.0, req=req)
            if not destroyed:
                step_failures["timeout_destroyed"] = step_failures.get("timeout_destroyed", 0) + 1
            else:
                completed_steps += 1
            time.sleep(0.04)

            if i == 10 and count >= 20:
                checkpoints.append(sample_checkpoint(10, g_idle_sec, "after_10"))
            elif i == 100 and count > 100:
                checkpoints.append(sample_checkpoint(100, g_idle_sec, "after_100"))

        t_end = time.monotonic()
        diag_end_cp_taken = False
        while True:
            elapsed = time.monotonic() - t_end
            sm = sample_rusage(pid)
            if sm:
                sm["elapsed_s"] = round(elapsed, 2)
                sm["threads"] = thread_count(pid)
                m1_samples.append(sm)
            if with_diagnostics and not diag_end_cp_taken and elapsed >= g_idle_sec:
                snapshot_vmmap_heap(pid, out_dir, f"after_{count}_{g_idle_sec}s")
                diag_end_cp_taken = True
            if elapsed >= m1_idle_sec + 3.0:
                break
            time.sleep(1.0)
        if with_diagnostics:
            snapshot_vmmap_heap(pid, out_dir, f"m1_{m1_idle_sec}s", include_leaks=True)
    finally:
        terminate_proc(pid, data_dir, app_path)
        shutil.rmtree(data_dir, ignore_errors=True)

    # Final checkpoint comes from the m1_samples series at g_idle_sec (unless count > 100 already recorded 100)
    if count >= 20:
        end_cp_samples = [s for s in m1_samples if s["elapsed_s"] <= g_idle_sec + 3.0]
        end_cp_summary = summarize_idle_series(end_cp_samples, g_idle_sec)
        checkpoints.append(
            {
                "capture_index": count,
                "requested_wait_sec": g_idle_sec,
                "actual_wait_sec": end_cp_summary["actual_idle_sec"],
                "sample_count": end_cp_summary["sample_count"],
                "t5_mib": end_cp_summary["t5_mib"],
                "t30_mib": end_cp_summary["t30_mib"],
                "end_mib": end_cp_summary["end_mib"],
            }
        )

    evs = read_trace_events(trace_path)
    parsed = extract_capture_timings(evs)
    ok_rows = parsed["ok_rows"]
    first_row = ok_rows[0] if ok_rows else None
    warmed = ok_rows[1:] if len(ok_rows) >= 2 else []

    (out_dir / "l1_rows.json").write_text(json.dumps(parsed["rows"], indent=2, ensure_ascii=False), encoding="utf-8")
    m1_file = out_dir / "m1_samples.jsonl"
    m1_file.write_text("\n".join(json.dumps(s) for s in m1_samples) + "\n", encoding="utf-8")

    m1_summary = summarize_idle_series(m1_samples, m1_idle_sec, prefix="m1_")
    g_summary = compute_g_metrics(checkpoints, count, g_idle_sec)

    all_failures = dict(step_failures)
    for k, v in parsed["failure_counts"].items():
        all_failures[f"parse_{k}"] = v
    total_failures = max(count - len(ok_rows), sum(step_failures.values()))
    formal_l1 = (len(warmed) >= 100 and m1_idle_sec >= 180) or (count == 100 and g_summary["g_formal_valid"] and m1_idle_sec >= 180)

    res: dict[str, Any] = {
        "scenario": "l1_m1_g",
        "mode": "formal" if formal_l1 else "quick_diagnostic",
        "metric_scope": "internal_proxy_cmd_to_first_paint",
        "start_time": start_time,
        "pid": pid,
        "requested_count": count,
        "completed_steps": completed_steps,
        "completed_ok": len(ok_rows),
        "steady_count": len(warmed),
        "failures": total_failures,
        "failure_rate": round(total_failures / count, 4) if count else 0.0,
        "failure_reasons": all_failures,
        "settings_released": settings_released,
        "pre_idle_mib": pre_mem["phys_footprint_mib"] if pre_mem else None,
        "op_sample_peak_mib": round(op_peak, 3),
        "process_peak_mib": max((s["peak_phys_footprint_mib"] for s in m1_samples), default=0.0),
        "first_capture": first_row,
        "m1_samples_file": m1_file.name,
    }
    res.update(g_summary)
    res.update(m1_summary)

    for k in (
        "t6_minus_t0_ms",
        "shareable_ms",
        "filter_ms",
        "windows_ms",
        "shot_ms",
        "from_cgimage_ms",
        "main_queue_wait_ms",
        "overlay_construct_ms",
        "canvas_popovers_ms",
        "toolbar_ms",
        "shortcuts_ms",
        "enable_tools_ms",
        "pre_show_ms",
        "qt_show_ms",
        "show_ms",
        "focus_ms",
        "paint_wait_ms",
        "paint_exec_ms",
        "first_paint_after_focus_ms",
    ):
        res[f"l1_{k}"] = summarize_ms([r[k] for r in warmed if k in r])
    return res


def run_m2(app_path: Path, out_dir: Path, idle_sec: int, with_diagnostics: bool) -> dict[str, Any]:
    """Measure CopyOnly (0), SaveAndCopyImage (1), SaveAndCopyFile (2) separately with output verification."""
    results: dict[str, Any] = {}
    for action_id, label in ((0, "copy_only"), (1, "save_and_copy_image"), (2, "save_and_copy_file")):
        data_dir = Path(tempfile.mkdtemp(prefix=f"zisnap_m2_{label}_"))
        save_dir = data_dir / "saved"
        save_dir.mkdir(parents=True, exist_ok=True)
        trace_path = out_dir / f"m2_{label}_trace.jsonl"
        samples: list[dict[str, Any]] = []
        pid = launch_zisnap(app_path, data_dir, trace_path)
        verification: dict[str, Any] = {"ok": False}
        settings_released = False
        pre = None
        try:
            time.sleep(0.5)
            send_perf_cmd(data_dir, f"perf:set_finish_action:{action_id}|{save_dir}")
            send_perf_cmd(data_dir, "perf:close_settings")
            settings_released = bool(wait_for_event(trace_path, "lifecycle.settings_released", 1, timeout=26.0))
            time.sleep(2.0)
            pre = sample_rusage(pid)
            pb_before = verify_macos_pasteboard("any")

            send_perf_cmd(data_dir, "perf:capture_region")
            req = wait_for_new_request(trace_path, 0, timeout=5.0)
            paints = wait_for_event(trace_path, "T6.first_paint_end", 1, timeout=5.0, req=req)
            if not paints:
                verification = {"ok": False, "error": "timeout_t6"}
            else:
                send_perf_cmd(data_dir, "perf:drag_select:200,160,720,520")
                tb = wait_for_event(trace_path, "T7.toolbar_visible", 1, timeout=2.0, req=req)
                if not tb:
                    verification = {"ok": False, "error": "timeout_t7"}
                else:
                    send_perf_cmd(data_dir, "perf:copy_overlay")
                    destroyed = wait_for_event(trace_path, "T8.destroyed", 1, timeout=5.0, req=req)
                    time.sleep(0.3)
                    saved_files = sorted(p for p in save_dir.glob("*.png") if p.is_file() and p.stat().st_size > 0)
                    expected_file = saved_files[-1] if saved_files else None
                    if action_id == 0:
                        pb_after = verify_macos_pasteboard("image")
                        ok = (
                            bool(destroyed)
                            and pb_after.get("ok", False)
                            and pb_after.get("changeCount", -1) != pb_before.get("changeCount", -2)
                            and len(saved_files) == 0
                        )
                    elif action_id == 1:
                        pb_after = verify_macos_pasteboard("image")
                        ok = (
                            bool(destroyed)
                            and expected_file is not None
                            and pb_after.get("ok", False)
                            and pb_after.get("changeCount", -1) != pb_before.get("changeCount", -2)
                        )
                    else:
                        pb_after = verify_macos_pasteboard("file", expected_file)
                        ok = (
                            bool(destroyed)
                            and expected_file is not None
                            and pb_after.get("ok", False)
                            and pb_after.get("changeCount", -1) != pb_before.get("changeCount", -2)
                        )
                    verification = {
                        "ok": ok,
                        "destroyed": bool(destroyed),
                        "saved_file_count": len(saved_files),
                        "saved_file_bytes": expected_file.stat().st_size if expected_file else 0,
                        "pasteboard_changed": pb_after.get("changeCount") != pb_before.get("changeCount"),
                        "pasteboard_has_image": pb_after.get("hasImage", False),
                        "pasteboard_matches_file": pb_after.get("matchesExpectedFile", False),
                    }

            t0 = time.monotonic()
            while True:
                elapsed = time.monotonic() - t0
                s = sample_rusage(pid)
                if s:
                    s["elapsed_s"] = round(elapsed, 2)
                    samples.append(s)
                if elapsed >= idle_sec + 3.0:
                    break
                time.sleep(1.0)
            if with_diagnostics:
                snapshot_vmmap_heap(pid, out_dir, f"m2_{label}_end")
        finally:
            terminate_proc(pid, data_dir, app_path)
            shutil.rmtree(data_dir, ignore_errors=True)

        (out_dir / f"m2_{label}_samples.jsonl").write_text(
            "\n".join(json.dumps(s) for s in samples) + "\n", encoding="utf-8"
        )
        series = summarize_idle_series(samples, idle_sec)
        entry: dict[str, Any] = {
            "action": label,
            "action_id": action_id,
            "settings_released": settings_released,
            "verification": verification,
            "pre_idle_mib": pre["phys_footprint_mib"] if pre else None,
            "peak_mib": max((s["peak_phys_footprint_mib"] for s in samples), default=0.0),
        }
        entry.update(series)
        results[label] = entry
    return results


def run_ui_first_open(app_path: Path, out_dir: Path) -> dict[str, Any]:
    data_dir = Path(tempfile.mkdtemp(prefix="zisnap_uiopen_"))
    trace_path = out_dir / "ui_open_trace.jsonl"
    pid = launch_zisnap(app_path, data_dir, trace_path)
    try:
        time.sleep(0.6)
        send_perf_cmd(data_dir, "perf:close_settings")
        wait_for_event(trace_path, "lifecycle.settings_released", 1, timeout=26.0)
        time.sleep(1.0)
        send_perf_cmd(data_dir, "perf:open_clipboard")
        wait_for_event(trace_path, "ui.open_clipboard_us", 1, timeout=5.0)
        time.sleep(0.4)
        send_perf_cmd(data_dir, "perf:open_settings")
        wait_for_event(trace_path, "ui.open_settings_us", 1, timeout=5.0)
        time.sleep(0.4)
        send_perf_cmd(data_dir, "perf:open_history")
        wait_for_event(trace_path, "ui.open_history_us", 1, timeout=5.0)
        time.sleep(0.4)
    finally:
        terminate_proc(pid, data_dir, app_path)
        shutil.rmtree(data_dir, ignore_errors=True)
    evs = read_trace_events(trace_path)
    res: dict[str, Any] = {}
    for ev_name, key in (
        ("ui.open_clipboard_us", "first_clipboard_ms"),
        ("ui.open_settings_us", "reopen_settings_ms"),
        ("ui.open_history_us", "first_history_ms"),
    ):
        found = [e for e in evs if e.get("ev") == ev_name and "val" in e]
        if found:
            res[key] = round(found[0]["val"] / 1000.0, 2)
    return res


def format_opt_mib(val: float | None) -> str:
    return NOT_COLLECTED if val is None else f"{val:.3f} MiB"


def main() -> int:
    parser = argparse.ArgumentParser(description="Zi-Snap performance benchmark runner")
    parser.add_argument("--app", type=Path, default=Path("build-local/ZiSnap.app"))
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--scenario", choices=["m0", "l0", "l1_m1_g", "m2", "ui_open", "all"], default="all")
    parser.add_argument("--l0-runs", type=int, default=20)
    parser.add_argument("--l1-count", type=int, default=100)
    parser.add_argument("--idle-sec", type=int, default=180)
    parser.add_argument("--g-idle-sec", type=int, default=30)
    parser.add_argument("--diagnostics", action="store_true")
    args = parser.parse_args()

    args.out.mkdir(parents=True, exist_ok=True)
    report: dict[str, Any] = {
        "schema_version": 2,
        "params": {
            "scenario": args.scenario,
            "l0_runs": args.l0_runs,
            "l1_count": args.l1_count,
            "idle_sec": args.idle_sec,
            "g_idle_sec": args.g_idle_sec,
        },
        "env": collect_env_metadata(args.app.resolve()),
    }

    if args.scenario in ("m0", "all"):
        print(f"[bench] Running M0 (idle={args.idle_sec}s)...", flush=True)
        report["m0"] = run_m0(args.app.resolve(), args.out, args.idle_sec, args.diagnostics)
    if args.scenario in ("l0", "all"):
        print(f"[bench] Running L0 ({args.l0_runs} cold starts)...", flush=True)
        report["l0"] = run_l0(args.app.resolve(), args.out, args.l0_runs)
    if args.scenario in ("l1_m1_g", "all"):
        print(f"[bench] Running L1/M1/G (count={args.l1_count}, g_idle={args.g_idle_sec}s, m1_idle={args.idle_sec}s)...", flush=True)
        report["l1_m1_g"] = run_l1_m1_g(
            args.app.resolve(), args.out, args.l1_count, args.g_idle_sec, args.idle_sec, args.diagnostics
        )
    if args.scenario in ("m2", "all"):
        print(f"[bench] Running M2 (idle={args.idle_sec}s)...", flush=True)
        report["m2"] = run_m2(args.app.resolve(), args.out, args.idle_sec, args.diagnostics)
    if args.scenario in ("ui_open", "all"):
        print("[bench] Running UI first-open timings...", flush=True)
        report["ui_open"] = run_ui_first_open(args.app.resolve(), args.out)

    summary_path = args.out / "summary.json"
    summary_path.write_text(json.dumps(report, indent=2, ensure_ascii=False), encoding="utf-8")
    print(json.dumps(report, indent=2, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
