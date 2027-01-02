#!/usr/bin/env python3
"""Generate a peak-RSS comparison from a timed or memory-only benchmark artifact."""

import argparse
import json
import math
import statistics
from typing import NamedTuple, Optional


# Reference engines share their process with the wall-time column. Only
# tier-specific launches need a second column in the memory table.
LABELS = {
    "mir": "Lambda untyped JIT", "mir_typed": "Lambda typed JIT",
    "mir_auto_e2e": "Lambda untyped AUTO", "mir_typed_auto_e2e": "Lambda typed AUTO",
    "c2mir": "C2MIR", "c2mir_lambda_vm": "λ-VM", "lambdajs": "LambdaJS MIR",
    "lambdajs_e2e": "LambdaJS default", "quickjs": "QuickJS", "nodejs": "Node.js",
    "go": "Go", "julia": "Julia", "java": "Java", "erlang": "Erlang", "python": "Python",
}


def valid_peak(value):
    return isinstance(value, (int, float)) and value > 0 and math.isfinite(value)


def memory_rows(data):
    rows = []
    for suite, suite_rows in data.items():
        if suite.startswith("_") or not isinstance(suite_rows, dict):
            continue
        for name, row in suite_rows.items():
            raw = row.get("_peak_rss_bytes", row.get("_raw_bytes", {}))
            # Do not count untyped fallback cells as independent typed measurements.
            values = {engine: peak for engine, peak in raw.items()
                      if valid_peak(peak)
                      and row.get("_status", {}).get(engine, "ok")
                      in ("ok", "partial_ok", "wall_fallback")}
            rows.append((suite, name, values))
    return rows


def fmt_bytes(value):
    if value is None:
        return "—"
    if value >= 1 << 30:
        return f"{value / (1 << 30):.2f} GiB"
    return f"{value / (1 << 20):.1f} MiB"


def fmt_ratio(value):
    return "—" if value is None else f"{value:.2f}x"


def load_rows(path):
    with open(path) as stream:
        data = json.load(stream)
    return data.get("_metadata", {}), memory_rows(data)


class PeakStats(NamedTuple):
    count: int
    geo_bytes: Optional[float]
    matched: int
    geo_ratio: Optional[float]
    lower: int


def memory_baselines(rows):
    # The C port and the separately timed Lambda jq VM are distinct launches.
    return [key for key in ("nodejs", "c2mir")
            if any(valid_peak(raw.get(key)) for _, _, raw in rows)]


def peak_stats(rows, engine, baseline="nodejs"):
    """Weight workloads equally, matching the two processes before normalization."""
    peaks, ratios = [], []
    for _, _, raw in rows:
        value = raw.get(engine)
        if not valid_peak(value):
            continue
        peaks.append(value)
        reference = raw.get(baseline)
        if valid_peak(reference):
            ratios.append(value / reference)
    return PeakStats(len(peaks), statistics.geometric_mean(peaks) if peaks else None,
                     len(ratios), statistics.geometric_mean(ratios) if ratios else None,
                     sum(ratio < 1 for ratio in ratios))


def memory_engines(requested):
    allowed = set(requested or LABELS)
    if "mir" in allowed:
        allowed.update(("mir_auto_e2e", "mir_typed_auto_e2e", "mir_typed"))
    if "lambdajs" in allowed:
        allowed.add("lambdajs_e2e")
    if "c2mir" in allowed:
        allowed.add("c2mir_lambda_vm")
    return [e for e in LABELS if e in allowed]


def memory_labels(metadata):
    metadata = metadata or {}
    labels = LABELS.copy()
    if metadata.get("legacy_variants"):
        labels.update(mir="Lambda typed JIT (legacy)", mir_auto_e2e="Lambda typed AUTO (legacy)")
    elif metadata.get("mode") == "memory":
        labels.update(mir="Lambda untyped default" if metadata.get("typed_variants") else "Lambda registry",
                      mir_typed="Lambda typed default")
    if metadata.get("js_execution_backend"):
        labels["lambdajs_e2e"] = "LambdaJS default (" + metadata["js_execution_backend"].upper() + ")"
    return labels


def peak_comparisons(rows, engine, baselines):
    """Absolute peaks cover all valid rows. Each ratio has its own matched subset."""
    pairs = {key: peak_stats(rows, engine, key) for key in baselines}
    absolute = pairs[baselines[0]] if baselines else peak_stats(rows, engine)
    return absolute, pairs


def summary_cells(rows, engines, metadata=None, time_ratios=None):
    """Return the same figures for the terminal, standalone and overall reports."""
    labels = memory_labels(metadata)
    baselines = memory_baselines(rows)
    show_time = time_ratios and "nodejs" in baselines
    header = ["Engine"]
    if show_time:
        header.extend(["Exec / Node.js", "Wall / Node.js"])
    header.extend(["RSS rows", "Peak RSS geo mean"])
    for baseline in baselines:
        name = labels[baseline]
        header.extend([f"RSS / {name}", f"Δ vs {name}", f"Lower / matched ({name})"])
    table = [header]
    for engine in engines:
        stats, pairs = peak_comparisons(rows, engine, baselines)
        if not stats.count:
            continue
        cells = [labels[engine]]
        if show_time:
            # Only reference engines share a launch between the two timing series.
            default = engine.endswith("_e2e")
            execution = None if default else time_ratios.get(engine)
            wall = time_ratios.get(engine if default else engine + "_e2e")
            if engine in ("mir", "mir_typed", "lambdajs"):
                wall = None
            cells += [execution or "—", wall or "—"]
        cells += [str(stats.count), fmt_bytes(stats.geo_bytes)]
        for baseline, pair in pairs.items():
            compare = engine != baseline and pair.matched
            cells += [fmt_ratio(pair.geo_ratio),
                      f"{pair.geo_ratio - 1:+.1%}" if compare else "—",
                      f"{pair.lower}/{pair.matched}" if compare else "—"]
        table.append(cells)
    return table


def memory_summary(rows, requested=None, metadata=None, time_ratios=None):
    table = summary_cells(rows, memory_engines(requested), metadata, time_ratios)
    if len(table) == 1:
        return []
    lines = ["## Geometric means", "",
             "Each workload has equal weight. The geometric mean of peak resident set size (RSS) "
             "uses one peak per workload, taking the median across successful repetitions. "
             "Each peak includes startup, compilation, execution and verification."]
    if metadata and metadata.get("runs") == 1:
        lines += ["", "This run used one process per workload and mode. Small differences "
                  "may vary across runs."]
    baselines = memory_baselines(rows)
    if baselines:
        names = " and ".join(LABELS[b] for b in baselines)
        lines += ["", f"Peak RSS is compared with {names}. Each baseline is **1.00x** in its own "
                  "column. Ratios are geometric means of engine / baseline on workloads measured "
                  "by both. Lower / matched counts peaks strictly below that baseline."]
    if "c2mir" in baselines and any("c2mir_lambda_vm" in raw for _, _, raw in rows):
        lines += ["", "C2MIR measures the C port. The λ-VM row measures the separate Lambda "
                  "implementation of the jq virtual machine and contributes no baseline samples."]
    if time_ratios and "nodejs" in baselines:
        lines += ["", "Execution and wall times use Node.js as the baseline. Lambda and LambdaJS "
                  "report execution time for compiled runs and wall time for default runs. A fraction "
                  "after a time ratio shows partial coverage. Only positive timings contribute."]
    lines += ["", "| " + " | ".join(table[0]) + " |", "|---|" + "---:|" * (len(table[0]) - 1)]
    lines.extend("| " + " | ".join(row) + " |" for row in table[1:])
    return lines


def peak_cell(rows, engine, baselines):
    stats, pairs = peak_comparisons(rows, engine, baselines)
    value = fmt_bytes(stats.geo_bytes)
    if not stats.count or not baselines or baselines == [engine]:
        return value
    ratios = []
    for pair in pairs.values():
        coverage = f", {pair.matched}/{len(rows)}" if 0 < pair.matched < len(rows) else ""
        ratios.append(fmt_ratio(pair.geo_ratio) + coverage)
    return f"{value} ({' / '.join(ratios)})"


def memory_tables(rows, requested=None, metadata=None):
    engines = [e for e in memory_engines(requested) if any(e in raw for _, _, raw in rows)]
    if not engines:
        return []
    labels = memory_labels(metadata)
    baselines = memory_baselines(rows)
    lines = []
    if baselines:
        names = " / ".join(labels[b] for b in baselines)
        lines += [f"Ratios in parentheses follow the order **{names}**. A fraction after "
                  "a ratio indicates partial coverage.", ""]
    lines += [
        "A dash marks an unavailable measurement, including a reused untyped result.",
        "",
        "| Engine | Rows | Arithmetic mean | Median | Minimum | Maximum | Largest workload |",
        "|---|---:|---:|---:|---:|---:|---|",
    ]
    for engine in engines:
        measured = [(raw[engine], suite, name) for suite, name, raw in rows if engine in raw]
        largest, suite, name = max(measured)
        peaks = [peak for peak, _, _ in measured]
        lines.append(f"| {labels[engine]} | {len(measured)} | {fmt_bytes(statistics.mean(peaks))} | "
                     f"{fmt_bytes(statistics.median(peaks))} | {fmt_bytes(min(peaks))} | "
                     f"{fmt_bytes(largest)} | {suite}/{name} |")
    groups = {}
    for row in rows:
        groups.setdefault(row[0], []).append(row)
    if len(groups) > 1:
        lines += ["", "### Peak RSS geometric means by suite", "",
                  "| Suite | " + " | ".join(labels[e] for e in engines) + " |",
                  "|---|" + "---:|" * len(engines)]
        for suite, subset in groups.items():
            cells = [peak_cell(subset, engine, baselines) for engine in engines]
            lines.append(f"| {suite} | " + " | ".join(cells) + " |")
    lines += ["", "### Peak RSS by workload", "",
              "| Benchmark | " + " | ".join(labels[e] for e in engines) + " |",
              "|---|" + "---:|" * len(engines)]
    for row in rows:
        suite, name, _ = row
        cells = [peak_cell([row], engine, baselines) for engine in engines]
        lines.append(f"| {suite}/{name} | " + " | ".join(cells) + " |")
    return lines


def render(metadata, rows, source_path):
    lines = [
        "# Benchmark peak resident memory",
        "",
        f"Source file `{source_path}`",
        "",
        f"Run completed {metadata.get('finished_at', 'at an unrecorded time')} "
        f"on {metadata.get('platform', 'an unrecorded platform')}.",
        "",
        f"Lambda revision `{metadata.get('lambda_commit', 'unknown')}`",
        "",
        f"Node.js `{metadata.get('node_version') or 'unrecorded'}`",
        "",
        f"Peak RSS source `{metadata.get('peak_rss_source') or 'unspecified'}`",
        "",
    ]
    summary = memory_summary(rows, metadata=metadata)
    if summary:
        lines.extend(summary + ["", "## Peak resident memory", ""])
        lines.extend(memory_tables(rows, metadata=metadata))
    else:
        lines.append("No process memory measurements were recorded.")
    return "\n".join(lines) + "\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input", nargs="?", default="test/benchmark/memory_results.json")
    parser.add_argument("output", nargs="?", default="test/benchmark/Memory_Comparison.md")
    args = parser.parse_args()
    metadata, rows = load_rows(args.input)
    with open(args.output, "w") as stream:
        stream.write(render(metadata, rows, args.input))
    print(f"Wrote {args.output} ({len(rows)} rows)")


if __name__ == "__main__":
    main()
