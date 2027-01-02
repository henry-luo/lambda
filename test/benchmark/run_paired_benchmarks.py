#!/usr/bin/env python3
"""Interleaved A/B runner for matched Lambda release binaries.

Each pair runs the same script once with the control binary and once
with the candidate binary.  The order alternates by pair so host drift is not
systematically assigned to one binary.  Timing samples and observable stdout
digests are retained in a JSON artifact under ``temp/``.

Both Lambda MIR and LambdaJS use this causal gate; the normal benchmark matrix
remains the publication snapshot runner.
"""

import argparse
import datetime
import hashlib
import json
import math
import os
from pathlib import Path
import platform
import random
import statistics
import sys

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
PROJECT_ROOT = os.path.join(SCRIPT_DIR, "..", "..")
if PROJECT_ROOT not in sys.path:
    sys.path.insert(0, PROJECT_ROOT)
sys.path.insert(0, os.path.join(PROJECT_ROOT, "test/interp"))
os.chdir(PROJECT_ROOT)

from benchmark_process import RSS_SOURCE, measure_process  # noqa: E402
from lambda_process import parse_interp_stats  # noqa: E402
from run_benchmarks import (  # noqa: E402
    JETSTREAM_LJS,
    NAVIER_STOKES_DENSITY_ORACLE_V1,
    build_benchmark_list,
    expand_benchmark_js,
    jetstream_post_timing_oracle_marker,
    make_jetstream_ljs_wrapper,
    mir_script_variants,
    parse_timing, reports_failure,
)
from benchmark_provenance import (  # noqa: E402
    c2mir_source_corpus, command_output, hashed_file_corpus, sha256_file,
)


TIMING_LINE = "__TIMING__:"
DEFAULT_BOOTSTRAP_RESAMPLES = 10000
DEFAULT_BOOTSTRAP_SEED = 260026


def oracle_expected_stdout(oracle_id):
    return jetstream_post_timing_oracle_marker(oracle_id)


def normalized_stdout(stdout):
    """Remove only the nondeterministic timing marker before hashing output."""
    lines = []
    for line in stdout.splitlines():
        if TIMING_LINE not in line:
            lines.append(line.rstrip())
    return "\n".join(lines).strip()


def median(values):
    if not values:
        return None
    ordered = sorted(values)
    return ordered[len(ordered) // 2]


def run_once(binary, script, timeout_s, language="lambda", tier="jit",
             expected_stdout_text=None, js_runtime="formal", command=None,
             environment=None, strict_timing=False, exact_stdout=False, capture_output=False):
    """Run one script and return a serializable timing/observable record."""
    if command is None:
        command = [binary, "js" if language == "js" else "run", script]
        if language == "js" and js_runtime in ("mvp", "mvp-lmd"):
            command.insert(2, "--runtime=" + js_runtime)
    environment = os.environ.copy() if environment is None else environment.copy()
    if language == "lambda":
        environment["LAMBDA_EXEC_BACKEND"] = tier
        # pre-2026-10-03 name, still read by the archived binaries this compares
        environment["LAMBDA_TIER"] = tier
    try:
        process = measure_process(command, timeout_s, env=environment, text=not exact_stdout)
        stdout, stderr = process.stdout, process.stderr
    except OSError as error:
        return {
            "status": "launch_error",
            "wall_ms": None,
            "peak_rss_bytes": None,
            "exec_ms": None,
            "returncode": None,
            "error": str(error),
            "stdout_sha256": None,
            "stderr_sha256": None,
            "stdout_contains_expected": None,
        }

    invalid_output = False
    if exact_stdout:
        try:
            stdout = stdout.decode('utf-8')
        except UnicodeDecodeError:
            stdout = stdout.decode('utf-8', errors='replace')
            invalid_output = True
        stderr = stderr.decode('utf-8', errors='replace')
    stable_stdout = ''.join(line for line in stdout.splitlines(keepends=True)
                            if not line.startswith('__TIMING__:')) if exact_stdout else normalized_stdout(stdout)
    stdout_hash = hashlib.sha256(stable_stdout.encode("utf-8")).hexdigest()
    stderr_hash = hashlib.sha256((stderr or "").encode("utf-8")).hexdigest()
    strict_interp = language == "lambda" and tier == "interp"
    interp_stats = parse_interp_stats(stderr) if strict_interp else None
    exec_ms = None
    if process.timed_out:
        status = 'timeout'
    elif invalid_output:
        status = 'invalid_output'
    elif process.returncode != 0:
        status = f"exit_{process.returncode}"
    elif reports_failure(stdout):
        status = "wrong_output"
    elif strict_interp and (interp_stats is None or interp_stats[0] < 1 or interp_stats[1:] != (0, 0)):
        status = "invalid_tier"
    else:
        exec_ms = parse_timing(stdout, strict=strict_timing)
        status = "ok" if exec_ms is not None else "invalid_timing" if strict_timing else "wall_fallback"
    result = {
        "status": status,
        "wall_ms": process.wall_ms,
        "peak_rss_bytes": process.peak_rss_bytes,
        "exec_ms": exec_ms,
        "returncode": process.returncode,
        "stdout_sha256": stdout_hash,
        "stderr_sha256": stderr_hash,
        "stdout_contains_expected": (
            expected_stdout_text in stable_stdout
            if expected_stdout_text is not None else None
        ),
    }
    if strict_interp:
        result["interp_stats"] = interp_stats
    if capture_output:
        result.update(stdout=stdout, stderr=stderr, stable_stdout=stable_stdout)
    return result


def status_counts(samples):
    counts = {}
    for sample in samples:
        status = sample["status"]
        counts[status] = counts.get(status, 0) + 1
    return counts


def summarize_side(samples):
    values = [sample["exec_ms"] for sample in samples if sample["exec_ms"] is not None]
    return {
        "median_exec_ms": median(values),
        "status_counts": status_counts(samples),
        "successful_samples": len(values),
    }


def paired_ratio_bootstrap(valid_pairs, resamples, seed):
    """Paired-bootstrap bounds; retain the historical one-sided upper gate."""
    observations = [
        (pair["control"]["exec_ms"], pair["candidate"]["exec_ms"])
        for pair in valid_pairs
    ]
    if not observations:
        return None
    rng = random.Random(seed)
    ratios = []
    count = len(observations)
    for _ in range(resamples):
        sampled = [observations[rng.randrange(count)] for _ in range(count)]
        control_median = median([pair[0] for pair in sampled])
        candidate_median = median([pair[1] for pair in sampled])
        if control_median and candidate_median is not None:
            ratios.append(candidate_median / control_median)
    if not ratios:
        return None
    ratios.sort()
    upper_index = max(0, math.ceil(0.95 * len(ratios)) - 1)
    return {
        "method": "paired_bootstrap_ratio_of_medians",
        "confidence": 0.95,
        "tail": "one_sided_upper",
        "seed": seed,
        "resamples_requested": resamples,
        "resamples_valid": len(ratios),
        "upper_bound": ratios[upper_index],
        "two_sided_confidence": 0.95,
        "two_sided_lower_bound": ratios[max(0, math.ceil(0.025 * len(ratios)) - 1)],
        "two_sided_upper_bound": ratios[max(0, math.ceil(0.975 * len(ratios)) - 1)],
    }


def compare_row(control, candidate, control_script, candidate_script, pairs, timeout_s,
                language="lambda", tier="jit", expected_stdout_text=None,
                bootstrap_resamples=DEFAULT_BOOTSTRAP_RESAMPLES,
                bootstrap_seed=DEFAULT_BOOTSTRAP_SEED,
                control_js_runtime="formal", candidate_js_runtime="formal", warmups=1,
                sample_runner=run_once):
    control_samples = []
    candidate_samples = []
    pair_records = []
    warmup_records = []
    for pair_index in range(-warmups, pairs):
        control_first = pair_index % 2 == 0
        order = "control,candidate" if control_first else "candidate,control"
        first_binary = control if control_first else candidate
        second_binary = candidate if control_first else control
        first_label = "control" if control_first else "candidate"
        second_label = "candidate" if control_first else "control"
        first_script = control_script if first_label == "control" else candidate_script
        second_script = candidate_script if second_label == "candidate" else control_script
        runtimes = {"control": control_js_runtime, "candidate": candidate_js_runtime}
        first = sample_runner(first_binary, first_script, timeout_s, language, tier,
                         expected_stdout_text, runtimes[first_label],
                         strict_timing=True, exact_stdout=tier == "interp", capture_output=True)
        second = sample_runner(second_binary, second_script, timeout_s, language, tier,
                          expected_stdout_text, runtimes[second_label],
                          strict_timing=True, exact_stdout=tier == "interp", capture_output=True)
        samples = {first_label: first, second_label: second}
        if pair_index < 0:
            warmup_records.append({"order": order, **samples})
            continue
        control_samples.append(samples["control"])
        candidate_samples.append(samples["candidate"])
        pair_records.append({
            "pair_index": pair_index + 1,
            "order": order,
            "control": samples["control"],
            "candidate": samples["candidate"],
            "stdout_equal": (
                samples["control"]["stdout_sha256"] is not None
                and samples["control"]["stdout_sha256"] == samples["candidate"]["stdout_sha256"]
            ),
            "expected_stdout_matches": (
                samples["control"].get("stdout_contains_expected") is not False
                and samples["candidate"].get("stdout_contains_expected") is not False
            ),
        })
        print(".", end="", flush=True)

    control_summary = summarize_side(control_samples)
    candidate_summary = summarize_side(candidate_samples)
    control_median = control_summary["median_exec_ms"]
    candidate_median = candidate_summary["median_exec_ms"]
    ratio = None
    if control_median and candidate_median:
        ratio = candidate_median / control_median
    valid_pairs = [
        pair for pair in pair_records
        if pair["control"]["status"] == pair["candidate"]["status"] == "ok"
        and pair["stdout_equal"] and pair["expected_stdout_matches"]
    ]
    candidate_wins = sum(
        pair["candidate"]["exec_ms"] < pair["control"]["exec_ms"]
        for pair in valid_pairs
    )
    # Keep both memory medians on the same correct, matched pairs. Older
    # custom sample runners can provide timings without RSS.
    memory_pairs = [pair for pair in valid_pairs if all(
        pair[side].get("peak_rss_bytes") for side in ("control", "candidate"))]
    for side, summary in (("control", control_summary), ("candidate", candidate_summary)):
        peaks = [pair[side]["peak_rss_bytes"] for pair in memory_pairs]
        summary["median_peak_rss_bytes"] = statistics.median(peaks) if peaks else None
    memory_ratio = (candidate_summary["median_peak_rss_bytes"] / control_summary["median_peak_rss_bytes"]
                    if memory_pairs else None)
    uncertainty = paired_ratio_bootstrap(valid_pairs, bootstrap_resamples,
                                         bootstrap_seed)
    return {
        "control_script": control_script,
        "candidate_script": candidate_script,
        "pairs_requested": pairs,
        "pairs_valid": len(valid_pairs),
        "timeout_s": timeout_s,
        "control": control_summary,
        "candidate": candidate_summary,
        "candidate_over_control_median_ratio": ratio,
        "peak_rss_pairs_valid": len(memory_pairs),
        "candidate_over_control_peak_rss_ratio": memory_ratio,
        "candidate_over_control_paired_uncertainty": uncertainty,
        "candidate_wins": candidate_wins,
        "stdout_equal_all": bool(pair_records) and all(pair["stdout_equal"] for pair in pair_records),
        "expected_stdout_matches_all": (
            bool(pair_records) and all(pair["expected_stdout_matches"] for pair in pair_records)
            if expected_stdout_text is not None else None
        ),
        "pairs": pair_records,
        "warmups": warmup_records,
        "warmups_valid": all(
            pair["control"]["status"] == pair["candidate"]["status"] == "ok"
            and pair["control"]["stdout_sha256"] == pair["candidate"]["stdout_sha256"]
            and all(pair[lane]["stdout_contains_expected"] is not False
                    for lane in ("control", "candidate"))
            for pair in warmup_records
        ),
    }


def print_comparison(row):
    ratio = row["candidate_over_control_median_ratio"]
    ratio_text = "n/a" if ratio is None else f"{ratio:.4f}"
    rss = row["candidate_over_control_peak_rss_ratio"]
    memory = "n/a"
    if rss is not None:
        old, new = (row[side]["median_peak_rss_bytes"] / (1 << 20) for side in ("control", "candidate"))
        memory = f"{old:.2f} → {new:.2f} MiB ({rss:.4f}x)"
    print(f" ratio={ratio_text} wins={row['candidate_wins']}/{row['pairs_valid']}"
          f" stdout_equal={row['stdout_equal_all']} peak RSS={memory}")


def tree_sha256(root):
    """Hash every regular file below root, including its relative path."""
    digest = hashlib.sha256()
    root = os.path.abspath(root)
    for directory, subdirs, filenames in os.walk(root):
        subdirs.sort()
        for filename in sorted(filenames):
            path = os.path.join(directory, filename)
            if not os.path.isfile(path):
                continue
            relative = os.path.relpath(path, root).replace(os.sep, "/")
            digest.update(relative.encode("utf-8"))
            digest.update(b"\0")
            with open(path, "rb") as stream:
                for block in iter(lambda: stream.read(1024 * 1024), b""):
                    digest.update(block)
    return digest.hexdigest()


def lambda_source_corpus():
    """Record all workspace Lambda sources so imports outside a script's directory are covered."""
    paths = []
    for directory, subdirs, filenames in os.walk(PROJECT_ROOT):
        if os.path.abspath(directory) == os.path.abspath(PROJECT_ROOT):
            subdirs[:] = [name for name in subdirs if name not in (".git", "temp")]
        subdirs.sort()
        for filename in sorted(filenames):
            if not filename.endswith(".ls"):
                continue
            path = os.path.join(directory, filename)
            if os.path.isfile(path):
                paths.append(path)
    return hashed_file_corpus(paths, PROJECT_ROOT)


def lambda_build_source_corpus():
    """Hash production and bundled source inputs, including dirty edits."""
    roots = ("lambda", "lib", "radiant", "builtins", "lmd", "modules", "utils")
    suffixes = (".c", ".h", ".cpp", ".hpp", ".cc", ".mm", ".m",
                ".inc", ".json", ".py", ".js", ".lua")
    ignored = {".git", "build", "build_temp", "node_modules", "temp", "out", "cmake_build"}
    paths = []
    for root_name in roots:
        root = os.path.join(PROJECT_ROOT, root_name)
        if not os.path.isdir(root):
            continue
        for directory, subdirs, filenames in os.walk(root):
            subdirs[:] = sorted(name for name in subdirs if name not in ignored)
            for filename in filenames:
                path = os.path.join(directory, filename)
                if filename.endswith(suffixes) and os.path.isfile(path):
                    paths.append(path)
    return hashed_file_corpus(paths, PROJECT_ROOT)


def lambda_build_manifest():
    """Freeze build configuration and source revisions alongside binary hashes."""
    files = ("build_lambda_config.json", "Makefile", "utils/generate_premake.py",
             "test/benchmark/run_paired_benchmarks.py", "test/benchmark/benchmark_process.py",
             "test/benchmark/run_benchmarks.py", "test/benchmark/benchmark_provenance.py")
    return {
        "files": {path: sha256_file(os.path.join(PROJECT_ROOT, path)) for path in files},
        "source_corpus": lambda_build_source_corpus(),
        "mir_revision": command_output(["git", "-C", "lambda/mir", "rev-parse", "HEAD"]),
        "compiler": command_output(["clang++", "--version"]),
        "build_environment": {
            key: value for key, value in sorted(os.environ.items())
            if key in ("CC", "CXX", "CFLAGS", "CXXFLAGS", "LDFLAGS")
            or key.startswith("LAMBDA_")
        },
    }


def native_module_manifest(control, candidate):
    """Freeze module search roots and native images used by either host."""
    configured = os.environ.get("JUBE_MODULE_PATH", "")
    roots = [path for path in configured.split(os.pathsep) if path]
    roots += [str(Path(binary).resolve().parent / "modules")
              for binary in (control, candidate)]
    roots.append(os.path.join(PROJECT_ROOT, "modules"))
    roots = list(dict.fromkeys(os.path.abspath(path) for path in roots))
    paths = {str(path) for root in roots for path in Path(root).rglob("*")
             if path.is_file() and (path.name in ("module.json", "module-set.json")
                                    or path.suffix in (".dylib", ".so", ".dll"))}
    return {"configured_path": configured, "search_roots": roots,
            "corpus": hashed_file_corpus(paths, PROJECT_ROOT)}


def finalize_provenance(metadata, control, candidate):
    """Detect source or binary changes during a long paired campaign."""
    metadata["finished_at"] = datetime.datetime.now().isoformat(timespec="seconds")
    metadata["control"]["final_sha256"] = sha256_file(control)
    metadata["candidate"]["final_sha256"] = sha256_file(candidate)
    metadata["binary_inputs_stable"] = all(
        metadata[name]["sha256"] == metadata[name]["final_sha256"]
        for name in ("control", "candidate")
    )
    if "lambda_source_corpus" in metadata:
        final_corpus = lambda_source_corpus()
        metadata["lambda_source_corpus_final_sha256"] = final_corpus["sha256"]
        metadata["lambda_source_corpus_stable"] = (
            metadata["lambda_source_corpus"]["sha256"] == final_corpus["sha256"]
        )
        final_c = c2mir_source_corpus()
        metadata["c2mir_source_corpus_final_sha256"] = final_c["sha256"]
        metadata["c2mir_source_corpus_stable"] = (
            metadata["c2mir_source_corpus"]["sha256"] == final_c["sha256"]
        )
    if "lambda_build_manifest" in metadata:
        metadata["lambda_build_manifest_stable"] = (
            metadata["lambda_build_manifest"] == lambda_build_manifest()
        )
    if "native_module_manifest" in metadata:
        metadata["native_module_manifest_stable"] = (
            metadata["native_module_manifest"] == native_module_manifest(control, candidate)
        )


def source_provenance(script, source_root=None):
    """Record entry and transitive-source-tree identities for a timed script."""
    script = os.path.abspath(script)
    source_root = os.path.abspath(source_root or os.path.dirname(script))
    if not os.path.isfile(script):
        raise ValueError(f"source script does not exist: {script}")
    if not os.path.isdir(source_root):
        raise ValueError(f"source root does not exist: {source_root}")
    return {
        "path": script,
        "sha256": sha256_file(script),
        "source_root": source_root,
        "source_tree_sha256": tree_sha256(source_root),
    }


def load_manifest_rows(path):
    """Load explicit source pairs without silently falling back to benchmark discovery."""
    with open(path) as stream:
        manifest = json.load(stream)
    rows = manifest.get("rows")
    if not isinstance(rows, list) or not rows:
        raise ValueError("manifest must contain a non-empty rows array")
    loaded = []
    for index, row in enumerate(rows):
        if not isinstance(row, dict):
            raise ValueError(f"manifest row {index + 1} is not an object")
        control_script = row.get("control_script", row.get("script"))
        candidate_script = row.get("candidate_script", row.get("script"))
        if not isinstance(control_script, str) or not isinstance(candidate_script, str):
            raise ValueError(f"manifest row {index + 1} needs script or both source-pair paths")
        loaded.append({
            "suite": row.get("suite", "manifest"),
            "name": row.get("name", f"row_{index + 1}"),
            "variant": row.get("variant", "typed"),
            "control_script": control_script,
            "candidate_script": candidate_script,
            "control_source_root": row.get("control_source_root", row.get("source_root")),
            "candidate_source_root": row.get("candidate_source_root", row.get("source_root")),
            "expected_stdout_text": row.get("expected_stdout_text"),
            "manifest_entry_sha256": row.get("script_sha256"),
        })
    return manifest, loaded


def parse_filters(value):
    if not value:
        return None
    return [part.strip() for part in value.split(",") if part.strip()]


def save_artifact(path, artifact):
    # preserve completed rows if a later workload is interrupted.
    staging = path + ".partial"
    with open(staging, "w") as stream:
        json.dump(artifact, stream, indent=2)
    os.replace(staging, path)


def main():
    parser = argparse.ArgumentParser(
        description="Interleaved A/B timing for two Lambda release binaries"
    )
    parser.add_argument("--control", required=True, help="control release binary")
    parser.add_argument("--candidate", required=True, help="candidate release binary")
    parser.add_argument("--language", choices=["lambda", "js"], default="lambda",
                        help="source language (default: lambda)")
    parser.add_argument("--control-js-runtime", choices=["formal", "legacy", "mvp", "mvp-lmd"], default="formal",
                        help="control JS entry (formal default; other selectors target archived binaries)")
    parser.add_argument("--candidate-js-runtime", choices=["formal", "legacy", "mvp", "mvp-lmd"], default="formal",
                        help="candidate JS entry (formal default; other selectors target archived binaries)")
    parser.add_argument("-s", "--suite", default=None, help="comma-separated suite filter")
    parser.add_argument("-b", "--bench", default=None, help="comma-separated benchmark filter")
    parser.add_argument(
        "--variants", choices=["untyped", "typed", "both"], default="both",
        help="Lambda script variants to compare (default: both)",
    )
    parser.add_argument("--tier", choices=["jit", "auto", "interp"], default="jit",
                        help="Lambda execution tier for Lambda sources (default: jit)")
    parser.add_argument("--manifest", default=None,
                        help="JSON file containing explicit same-source or source-pair rows")
    parser.add_argument("--jetstream-post-timing-oracle",
                        choices=[NAVIER_STOKES_DENSITY_ORACLE_V1], default=None,
                        help="run the selected JetStream semantic oracle after its timer")
    parser.add_argument("--source-pair", nargs=2, action="append",
                        metavar=("CONTROL_SCRIPT", "CANDIDATE_SCRIPT"),
                        help="compare two explicit source files; may be given more than once")
    parser.add_argument("-p", "--pairs", type=int, default=41, help="alternating pairs per row")
    parser.add_argument("--warmups", type=int, default=1, help="unmeasured pairs per row")
    parser.add_argument("--bootstrap-resamples", type=int,
                        default=DEFAULT_BOOTSTRAP_RESAMPLES,
                        help="paired bootstrap resamples per row (default: 10000)")
    parser.add_argument("--bootstrap-seed", type=int, default=DEFAULT_BOOTSTRAP_SEED,
                        help="fixed paired bootstrap seed (default: 260026)")
    parser.add_argument("-t", "--timeout", type=int, default=120, help="timeout per process")
    parser.add_argument(
        "-o", "--output", default=None,
        help="JSON artifact (default: temp/paired_benchmarks_<timestamp>.json)",
    )
    args = parser.parse_args()
    if args.pairs < 1:
        parser.error("--pairs must be positive")
    if args.warmups < 0:
        parser.error("--warmups must be nonnegative")
    if args.bootstrap_resamples < 1:
        parser.error("--bootstrap-resamples must be positive")
    if args.language != "js" and (args.control_js_runtime not in ("formal", "legacy") or
                                  args.candidate_js_runtime not in ("formal", "legacy")):
        parser.error("JavaScript runtime selection requires --language js")
    if args.language == "js" and args.tier == "interp":
        parser.error("--tier interp selects the Lambda AST interpreter and requires --language lambda")

    control = os.path.abspath(args.control)
    candidate = os.path.abspath(args.candidate)
    for label, path in (("control", control), ("candidate", candidate)):
        if not os.path.isfile(path) or not os.access(path, os.X_OK):
            parser.error(f"{label} binary is not executable: {path}")
    if args.manifest and args.source_pair:
        parser.error("--manifest and --source-pair cannot be combined")
    if args.jetstream_post_timing_oracle and args.language != "js":
        parser.error("--jetstream-post-timing-oracle requires --language js")

    suite_filters = parse_filters(args.suite)
    bench_filters = parse_filters(args.bench)
    manifest = None
    explicit_rows = []
    if args.manifest:
        manifest_path = os.path.abspath(args.manifest)
        try:
            manifest, explicit_rows = load_manifest_rows(manifest_path)
        except (OSError, ValueError, json.JSONDecodeError) as error:
            parser.error(f"invalid manifest: {error}")
    elif args.source_pair:
        for index, pair in enumerate(args.source_pair):
            explicit_rows.append({
                "suite": "source_pair",
                "name": f"pair_{index + 1}",
                "variant": "source_pair",
                "control_script": pair[0],
                "candidate_script": pair[1],
                "control_source_root": None,
                "candidate_source_root": None,
                "expected_stdout_text": None,
                "manifest_entry_sha256": None,
            })
    if explicit_rows and (suite_filters or bench_filters):
        explicit_rows = [
            row for row in explicit_rows
            if (not suite_filters or row["suite"] in suite_filters) and
            (not bench_filters or row["name"] in bench_filters)
        ]
        if not explicit_rows:
            parser.error("no explicit rows matched the supplied filters")
    benchmarks = []
    if not explicit_rows:
        benchmarks = build_benchmark_list(suite_filters, bench_filters)
        if not benchmarks:
            parser.error("no benchmarks matched the supplied filters")
        if args.jetstream_post_timing_oracle:
            if (len(benchmarks) != 1 or not benchmarks[0]["is_jetstream"] or
                    benchmarks[0]["name"] != "navier_stokes"):
                parser.error("the Navier post-timing oracle requires only jetstream/navier_stokes")

    timestamp = datetime.datetime.now().strftime("%Y%m%d_%H%M%S")
    output = args.output or os.path.join("temp", f"paired_benchmarks_{timestamp}.json")
    os.makedirs(os.path.dirname(output) or ".", exist_ok=True)
    variants = ["untyped", "typed"] if args.variants == "both" else [args.variants]
    if args.language == "js":
        variants = ["js"]
    if explicit_rows:
        variants = sorted({row["variant"] for row in explicit_rows})
    metadata = {
        "schema_version": 3,
        "started_at": datetime.datetime.now().isoformat(timespec="seconds"),
        "platform": f"{platform.system()} {platform.machine()}",
        "control": {"path": control, "sha256": sha256_file(control)},
        "candidate": {"path": candidate, "sha256": sha256_file(candidate)},
        "git_commit": command_output(["git", "rev-parse", "HEAD"]),
        "git_status": command_output(["git", "status", "--short"]),
        "power_state": command_output(["pmset", "-g", "batt"]) if platform.system() == "Darwin" else None,
        "os_version": platform.platform(),
        "mir_cache_disabled": os.environ.get("LAMBDA_DISABLE_MIR_CACHE"),
        "suite_filters": suite_filters or [],
        "bench_filters": bench_filters or [],
        "variants": variants,
        "language": args.language,
        "control_js_runtime": args.control_js_runtime if args.language == "js" else None,
        "candidate_js_runtime": args.candidate_js_runtime if args.language == "js" else None,
        "peak_rss_source": RSS_SOURCE,
        "peak_rss_unit": "bytes",
        "js_execution_backend": os.environ.get("JS_EXEC_BACKEND")
        if args.language == "js" else None,
        "tier": args.tier,
        "pairs": args.pairs,
        "warmups": args.warmups,
        "paired_uncertainty": {
            "method": "paired_bootstrap_ratio_of_medians",
            "confidence": 0.95,
            "tail": "one_sided_upper",
            "resamples": args.bootstrap_resamples,
            "seed": args.bootstrap_seed,
        },
        "timeout_s": args.timeout,
        "jetstream_post_timing_oracle": args.jetstream_post_timing_oracle,
        "command": " ".join(sys.argv),
        "lambda_build_manifest": lambda_build_manifest(),
        "native_module_manifest": native_module_manifest(control, candidate),
    }
    if args.language == "lambda":
        metadata["lambda_source_corpus"] = lambda_source_corpus()
        metadata["c2mir_source_corpus"] = c2mir_source_corpus()
    if args.manifest:
        metadata["manifest"] = {
            "path": manifest_path,
            "sha256": sha256_file(manifest_path),
            "schema_version": manifest.get("schema_version"),
            "metadata": manifest.get("metadata"),
        }
    artifact = {"_metadata": metadata, "rows": []}
    metadata["capture_complete"] = False
    save_artifact(output, artifact)
    if explicit_rows:
        print(f"Paired A/B: {len(explicit_rows)} explicit row(s), {args.pairs} pair(s)")
        for spec in explicit_rows:
            control_script = os.path.abspath(spec["control_script"])
            candidate_script = os.path.abspath(spec["candidate_script"])
            row = {
                "suite": spec["suite"],
                "name": spec["name"],
                "variant": spec["variant"],
                "control_script": control_script,
                "candidate_script": candidate_script,
                "expected_stdout_text": spec["expected_stdout_text"],
            }
            try:
                row["control_source"] = source_provenance(
                    control_script, spec["control_source_root"])
                row["candidate_source"] = source_provenance(
                    candidate_script, spec["candidate_source_root"])
            except ValueError as error:
                row["status"] = "missing_script"
                row["status_detail"] = str(error)
                artifact["rows"].append(row)
                save_artifact(output, artifact)
                print(f"\n{spec['suite']}/{spec['name']} missing script")
                continue
            expected_sha256 = spec["manifest_entry_sha256"]
            if expected_sha256 is not None:
                row["manifest_entry_sha256"] = expected_sha256
                row["manifest_entry_hash_matches"] = (
                    row["control_source"]["sha256"] == expected_sha256 and
                    row["candidate_source"]["sha256"] == expected_sha256
                )
                if not row["manifest_entry_hash_matches"]:
                    row["status"] = "source_hash_mismatch"
                    artifact["rows"].append(row)
                    save_artifact(output, artifact)
                    print(f"\n{spec['suite']}/{spec['name']} source hash mismatch")
                    continue
            print(f"\n{spec['suite']}/{spec['name']}[{spec['variant']}] ",
                  end="", flush=True)
            row.update(compare_row(control, candidate, control_script, candidate_script,
                                   args.pairs, args.timeout, args.language, args.tier,
                                   spec["expected_stdout_text"],
                                   args.bootstrap_resamples, args.bootstrap_seed,
                                   args.control_js_runtime, args.candidate_js_runtime, args.warmups))
            row["status"] = "ok" if row["pairs_valid"] == args.pairs else "partial_ok"
            if row["expected_stdout_matches_all"] is False or not row["stdout_equal_all"]:
                row["status"] = "wrong_output"
            elif not row["warmups_valid"]:
                row["status"] = "warmup_failed"
            artifact["rows"].append(row)
            save_artifact(output, artifact)
            print_comparison(row)
        finalize_provenance(metadata, control, candidate)
        metadata["capture_complete"] = True
        save_artifact(output, artifact)
        print(f"Saved paired artifact to {output}")
        return

    print(f"Paired A/B: {len(benchmarks)} row(s), {args.pairs} pair(s), variants={','.join(variants)}")
    for benchmark in benchmarks:
        untyped, typed = mir_script_variants(benchmark)
        scripts = {"untyped": untyped, "typed": typed}
        expected_stdout_text = None
        source_root = None
        if args.language == "js":
            script = benchmark["js_path"]
            if benchmark["is_jetstream"] and JETSTREAM_LJS.get(benchmark["name"]):
                source_root = os.path.dirname(JETSTREAM_LJS[benchmark["name"]])
                script = make_jetstream_ljs_wrapper(
                    benchmark["name"], JETSTREAM_LJS[benchmark["name"]], args.jetstream_post_timing_oracle)
                expected_stdout_text = oracle_expected_stdout(args.jetstream_post_timing_oracle)
            elif benchmark["suite"] == "awfy" and script:
                bundle = script.replace("2.js", "2_bundle.js")
                if os.path.exists(bundle):
                    script = bundle
            if script:
                if source_root is None:
                    source_root = os.path.dirname(script)
                # match the standard runner's helper expansion and LambdaJS port.
                script = expand_benchmark_js(script)
            scripts = {"js": script}
        for variant in variants:
            script = scripts[variant]
            row = {
                "suite": benchmark["suite"],
                "name": benchmark["name"],
                "variant": variant,
                "script": script,
            }
            if script is None or not os.path.exists(script):
                row["status"] = "missing_script"
                artifact["rows"].append(row)
                save_artifact(output, artifact)
                print(f"\n{benchmark['suite']}/{benchmark['name']}[{variant}] missing script")
                continue
            print(f"\n{benchmark['suite']}/{benchmark['name']}[{variant}] ", end="", flush=True)
            row["control_source"] = source_provenance(script, source_root)
            row["candidate_source"] = row["control_source"].copy()
            row.update(compare_row(control, candidate, script, script, args.pairs,
                                   args.timeout, args.language, args.tier, expected_stdout_text,
                                   args.bootstrap_resamples, args.bootstrap_seed,
                                   args.control_js_runtime, args.candidate_js_runtime, args.warmups))
            row["status"] = "ok" if row["pairs_valid"] == args.pairs else "partial_ok"
            if row["expected_stdout_matches_all"] is False or not row["stdout_equal_all"]:
                row["status"] = "wrong_output"
            elif not row["warmups_valid"]:
                row["status"] = "warmup_failed"
            artifact["rows"].append(row)
            save_artifact(output, artifact)
            print_comparison(row)

    finalize_provenance(metadata, control, candidate)
    metadata["capture_complete"] = True
    save_artifact(output, artifact)
    print(f"Saved paired artifact to {output}")


if __name__ == "__main__":
    main()
