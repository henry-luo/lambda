#!/usr/bin/env python3
"""Generate a peak-RSS comparison from a timed or memory-only benchmark artifact."""

import argparse
import json
import math
import statistics


# Reference engines share their process with the wall-time column. Only
# tier-specific launches need a second column in the memory table.
LABELS = {
    "mir": "Lambda-U", "mir_typed": "Lambda-T",
    "mir_auto_e2e": "Lambda-U AUTO", "mir_typed_auto_e2e": "Lambda-T AUTO",
    "c2mir": "C2MIR", "c2mir_lambda_vm": "λ-VM", "lambdajs": "LambdaJS MIR",
    "lambdajs_e2e": "LambdaJS default", "quickjs": "QuickJS", "nodejs": "Node.js",
    "go": "Go", "julia": "Julia", "java": "Java", "erlang": "Erlang", "python": "Python",
}


def memory_rows(data):
    rows = []
    for suite, suite_rows in data.items():
        if suite.startswith("_") or not isinstance(suite_rows, dict):
            continue
        for name, row in suite_rows.items():
            raw = row.get("_peak_rss_bytes", row.get("_raw_bytes", {}))
            # Do not count untyped fallback cells as independent typed measurements.
            values = {engine: peak for engine, peak in raw.items()
                      if peak and peak > 0 and row.get("_status", {}).get(engine, "ok")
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


def matched_geo_ratio(rows, engine):
    ratios = []
    for _, _, raw in rows:
        value = raw.get(engine)
        node = raw.get("nodejs")
        if value is not None and node is not None and node > 0:
            ratios.append(value / node)
    if not ratios:
        return None, 0
    return math.exp(sum(math.log(ratio) for ratio in ratios) / len(ratios)), len(ratios)


def memory_engines(requested):
    allowed = set(requested or LABELS)
    if "mir" in allowed:
        allowed.update(("mir_auto_e2e", "mir_typed_auto_e2e", "mir_typed"))
    if "lambdajs" in allowed:
        allowed.add("lambdajs_e2e")
    if "c2mir" in allowed:
        allowed.add("c2mir_lambda_vm")
    return [e for e in LABELS if e in allowed]


def memory_tables(rows, requested=None, metadata=None):
    engines = [e for e in memory_engines(requested) if any(e in raw for _, _, raw in rows)]
    if not engines:
        return []
    metadata = metadata or {}
    labels = LABELS.copy()
    if metadata.get("legacy_variants"):
        labels.update(mir="Lambda-T (legacy)", mir_auto_e2e="Lambda-T AUTO (legacy)")
    elif metadata.get("mode") == "memory":
        labels.update(mir="Lambda-U default" if metadata.get("typed_variants") else "Lambda registry",
                      mir_typed="Lambda-T default")
    if metadata.get("js_execution_backend"):
        labels["lambdajs_e2e"] = "LambdaJS default (" + metadata["js_execution_backend"].upper() + ")"
    lines = [
        "Each cell is the median of the successful processes’ peak resident set sizes (RSS). "
        "A peak covers startup, compilation, execution and verification. "
        "Reference engines appear once because both timers share a process. "
        "A dash marks unavailable measurements, including reused untyped results.",
        "",
        "| Engine | Rows | Mean | Median | Minimum | Maximum | Largest workload | Geo. ratio vs Node.js |",
        "|---|---:|---:|---:|---:|---:|---|---:|",
    ]
    for engine in engines:
        measured = [(raw[engine], suite, name) for suite, name, raw in rows if engine in raw]
        largest, suite, name = max(measured)
        peaks = [peak for peak, _, _ in measured]
        geo, matched = matched_geo_ratio(rows, engine)
        lines.append(f"| {labels[engine]} | {len(measured)} | {fmt_bytes(statistics.mean(peaks))} | "
                     f"{fmt_bytes(statistics.median(peaks))} | {fmt_bytes(min(peaks))} | "
                     f"{fmt_bytes(largest)} | {suite}/{name} | {fmt_ratio(geo)} ({matched} matched) |")
    lines += ["", "| Benchmark | " + " | ".join(labels[e] for e in engines) + " |",
              "|---|" + "---:|" * len(engines)]
    for suite, name, raw in rows:
        values = " | ".join(fmt_bytes(raw.get(engine)) for engine in engines)
        lines.append(f"| {suite}/{name} | {values} |")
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
        f"Peak RSS source `{metadata.get('peak_rss_source') or 'unspecified'}`",
        "",
    ]
    lines.extend(memory_tables(rows, metadata=metadata) or ["No process memory measurements were recorded."])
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
