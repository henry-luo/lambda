"""Per-process RSS collection, filtering and historical report compatibility."""
import io
import json
from pathlib import Path
import shlex
import sys
import tempfile
import unittest
from unittest.mock import patch

import benchmark_process as process
import compare_results
import gen_overall_result
import generate_memory_report as report
import merge_engine_results
import run_benchmarks as runner
import run_paired_benchmarks as paired


class BenchmarkMemoryTests(unittest.TestCase):
    def test_native_units_and_unknown_peaks(self):
        self.assertEqual(process.rss_bytes(123, "darwin"), 123)
        self.assertEqual(process.rss_bytes(123, "linux"), 123 * 1024)
        self.assertIsNone(process.rss_bytes(123, "win32"))
        self.assertIsNone(process.rss_bytes(0, "linux"))

    @unittest.skipUnless(process.RSS_SOURCE, "requires per-child RSS")
    def test_peak_belongs_to_this_process(self):
        # A cumulative RUSAGE_CHILDREN reading would charge the second child too.
        large = process.measure_process([sys.executable, "-c", "x = b'x' * (48 << 20)"], 10)
        small = process.measure_process([sys.executable, "-c", "pass"], 10)
        self.assertEqual((large.returncode, small.returncode), (0, 0))
        self.assertGreater(large.peak_rss_bytes, small.peak_rss_bytes + (16 << 20))

    def test_timing_without_rss_and_quoted_environment(self):
        command = shlex.join(["TRIAL=two words", sys.executable, "-c",
                              "import os; assert os.getenv('TRIAL') == 'two words'; print('__TIMING__:2.5')"])
        with patch.object(process, "RSS_SOURCE", None):
            wall, execution, ok, status, peak = runner.time_run_once(command, 10)
        self.assertGreater(wall, 0)
        self.assertEqual((execution, ok, status, peak), (2.5, True, "ok", None))

    def test_timeout_and_incorrect_output(self):
        result = process.measure_process([sys.executable, "-c", "import time; time.sleep(5)"], 0.05)
        self.assertTrue(result.timed_out)
        self.assertNotEqual(result.returncode, 0)
        command = [sys.executable, "-c", "print('FAIL\\n__TIMING__:1')"]
        self.assertEqual(runner.time_run_once(shlex.join(command), 10)[3], "wrong_output")
        sample = paired.run_once(None, None, 10, command=command, exact_stdout=True)
        self.assertEqual(sample["status"], "wrong_output")
        self.assertIn("peak_rss_bytes", sample)

    def test_partial_run_and_missing_rerun(self):
        data = {"suite": {"row": {}}}
        row = data["suite"]["row"]
        samples = [(4, 1, True, "ok", 100), (5, None, False, "exit_1", 900),
                   (6, 2, True, "ok", 200), (7, 3, True, "ok", None)]
        with patch.object(runner, "time_run_once", side_effect=samples):
            result = runner.time_run_benchmark("test", len(samples), 1)
        runner.record_time_result(data, {}, "suite", "row", "nodejs", *result, e2e_engine="nodejs_e2e")
        self.assertEqual(row["_status"]["nodejs"], "partial_ok")
        self.assertEqual(row["_peak_rss_bytes"], {"nodejs": 150, "nodejs_e2e": 150})
        self.assertEqual(row["_status_detail"]["nodejs"]["samples"][1]["peak_rss_bytes"], 900)
        runner.record_unavailable(data, {}, "suite", "row", "nodejs", "missing_file")
        self.assertFalse(row["_peak_rss_bytes"])
        self.assertFalse(row["_status_detail"])

    def test_matched_pairs_exclude_warmups_missing_and_unequal_results(self):
        samples = iter([(900, "ok"), (900, "ok"), (100, "ok"), (50, "ok"),
                        (500, "other"), (800, "ok"), (200, "ok"), (None, "ok")])

        def sample(*args, **kwargs):
            peak, digest = next(samples)
            return dict(status="ok", exec_ms=1, peak_rss_bytes=peak,
                        stdout_sha256=digest, stdout_contains_expected=None)

        result = paired.compare_row("old", "new", "script", "script", 3, 1,
                                    sample_runner=sample, bootstrap_resamples=10)
        self.assertEqual(result["pairs_valid"], 2)
        self.assertEqual(result["peak_rss_pairs_valid"], 1)
        self.assertEqual(result["control"]["median_peak_rss_bytes"], 100)
        self.assertEqual(result["candidate_over_control_peak_rss_ratio"], 0.5)

    def test_report_filtering_and_historical_compatibility(self):
        legacy = {"text": {"a": {"_raw_bytes": {"nodejs": 3 << 20}}}}
        self.assertIn("3.0 MiB", report.render({}, report.memory_rows(legacy), "test"))
        old = {"text": {"a": {"mir": 12}}}
        self.assertEqual(report.memory_tables(report.memory_rows(old)), [])
        row = {"_peak_rss_bytes": {"mir": 5, "mir_typed": 5, "lambdajs_e2e": 12,
                                   "nodejs": 3, "nodejs_e2e": 3},
               "_status": {"mir_typed": "untyped_fallback"}}
        rows = report.memory_rows({"text": {"a": row}})
        tables = "\n".join(report.memory_tables(rows, ["mir", "lambdajs"]))
        self.assertIn("LambdaJS default", tables)
        self.assertNotIn("Lambda-T", tables)
        self.assertNotIn("| Node.js |", tables)

    def test_comparison_and_old_merge_do_not_retain_stale_peaks(self):
        def artifact(peak):
            return {"text": {"a": {"lambdajs_e2e": 4, "_peak_rss_bytes": {"lambdajs_e2e": peak}}}}
        target = artifact(20)
        source = artifact(10)
        self.assertEqual(list(compare_results.peak_changes(target, source, ["lambdajs"])),
                         [("lambdajs_e2e", [(0.5, "text/a", 20, 10)])])
        merge_engine_results.merge(target, source, ["lambdajs_e2e"])
        self.assertEqual(target["text"]["a"]["_peak_rss_bytes"]["lambdajs_e2e"], 10)
        merge_engine_results.merge(target, {"text": {"a": {"lambdajs_e2e": 7}}}, ["lambdajs_e2e"])
        self.assertFalse(target["text"]["a"]["_peak_rss_bytes"])

    def test_comparison_skips_mismatched_sources_and_backends(self):
        row = {"_peak_rss_bytes": {"mir": 100, "lambdajs_e2e": 200, "nodejs": 50}}
        old = {"s": {"r": row}, "_metadata": {"typed_variants": False, "js_execution_backend": "ast"}}
        new = {"s": {"r": row}, "_metadata": {"typed_variants": True, "js_execution_backend": "auto"}}
        changes = list(compare_results.peak_changes(old, new, ["mir", "lambdajs", "nodejs"]))
        self.assertEqual(changes, [("nodejs", [(1, "s/r", 50, 50)])])

    def test_injected_comparison_renders_in_overall_report(self):
        Path("temp").mkdir(exist_ok=True)
        with tempfile.TemporaryDirectory(dir="temp") as folder:
            old, new = (Path(folder) / file for file in ("old.json", "new.json"))
            for path, peak in ((old, 100), (new, 75)):
                row = {"lambdajs": 2, "nodejs": 1, "_peak_rss_bytes": {"lambdajs": peak}}
                path.write_text(json.dumps({"awfy": {"test": row}}))
            args = ["compare", "--old", str(old), "--new", str(new), "--inject"]
            with patch.object(sys, "argv", args), patch.object(sys, "stdout", io.StringIO()):
                compare_results.main()
            lines = []
            gen_overall_result.write_historical_comparisons(
                lambda line="": lines.append(line), json.loads(new.read_text())["_metadata"])
            self.assertIn("| LambdaJS MIR | 1 | -25.0% |", lines)
