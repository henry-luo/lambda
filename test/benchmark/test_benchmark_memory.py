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
        self.assertNotIn("Lambda typed", tables)
        self.assertNotIn("| Node.js |", tables)

    def test_memory_geometric_means_weight_each_workload_once(self):
        mib = 1 << 20
        rows = [("s1", "a", {"mir": 4 * mib, "nodejs": 16 * mib}),
                ("s1", "b", {"mir": 8 * mib, "nodejs": 16 * mib}),
                ("s2", "c", {"mir": 16 * mib, "nodejs": 16 * mib})]
        stats = report.peak_stats(rows, "mir")
        self.assertAlmostEqual(stats.geo_bytes / mib, 8)
        self.assertAlmostEqual(stats.geo_ratio, 0.5)
        self.assertEqual((stats.count, stats.matched, stats.lower), (3, 3, 2))
        standalone = report.render({}, rows, "test")
        self.assertIn("| 3 | 8.0 MiB | 0.50x | -50.0% | 2/3 |", standalone)
        self.assertIn("| Node.js | 3 | 16.0 MiB | 1.00x |", standalone)
        self.assertIn("| s1 | 5.7 MiB (0.35x) | 16.0 MiB |", standalone)
        self.assertIn("| s1/a | 4.0 MiB (0.25x) | 16.0 MiB |", standalone)

    def test_only_matched_positive_peaks_contribute_to_node_ratios(self):
        data = {"suite": {
            "a": {"_peak_rss_bytes": {"mir": 4, "nodejs": 1}},
            "b": {"_peak_rss_bytes": {"mir": 16, "nodejs": 0}},
            "c": {"_peak_rss_bytes": {"mir": 100, "nodejs": 50}, "_status": {"mir": "timeout"}},
            "d": {"_peak_rss_bytes": {"mir": float("inf"), "nodejs": None}},
        }}
        rows = report.memory_rows(data)
        stats = report.peak_stats(rows, "mir")
        self.assertAlmostEqual(stats.geo_bytes, 8)
        self.assertAlmostEqual(stats.geo_ratio, 4)
        self.assertEqual((stats.count, stats.matched, stats.lower), (2, 1, 0))
        self.assertIn("4.00x | +300.0% | 0/1", report.render({}, rows, "test"))
        self.assertIsNone(report.peak_stats(rows, "lambdajs").geo_bytes)
        without_node = [("a", "b", {"mir": 1 << 20})]
        self.assertIsNone(report.peak_stats(without_node, "mir").geo_ratio)
        self.assertNotIn("RSS / Node.js", report.render({}, without_node, "test"))

    def test_time_and_peak_summary_keeps_separate_lambda_launches(self):
        mib = 1 << 20
        peaks = {"lambdajs": 2 * mib, "lambdajs_e2e": mib, "nodejs": mib, "c2mir": 4 * mib}
        row = {"_peak_rss_bytes": peaks, "lambdajs": 4, "nodejs": 2, "c2mir": 1,
               "lambdajs_e2e": 9, "nodejs_e2e": 3, "c2mir_e2e": 6}
        data = {"awfy": {"test": row}}
        with tempfile.TemporaryDirectory(dir="temp") as folder:
            source, target = Path(folder) / "input.json", Path(folder) / "report.md"
            args = ["generate", "--input", str(source), "--output", str(target)]
            for has_peaks in (True, False):
                if not has_peaks:
                    del row["_peak_rss_bytes"]
                source.write_text(json.dumps(data))
                with patch.object(sys, "argv", args), patch.object(sys, "stdout", io.StringIO()), \
                        patch.object(gen_overall_result, "read_cmd", return_value="unavailable"):
                    gen_overall_result.main()
                text = target.read_text()
                if has_peaks:
                    self.assertIn("| LambdaJS MIR | 2.00x | — | 1 | 2.0 MiB | 2.00x |", text)
                    self.assertIn("| LambdaJS default | — | 3.00x | 1 | 1.0 MiB | 1.00x |", text)
                    self.assertIn("| Node.js | 1.00x | 1.00x |", text)
                    self.assertIn("| C2MIR | 0.50x | 2.00x | 1 | 4.0 MiB |", text)
                    self.assertIn("2.0 MiB (2.00x / 0.50x)", text)
                    self.assertIn("1.0 MiB (1.00x / 0.25x)", text)
                else:
                    self.assertNotIn("Peak RSS", text)
                    self.assertNotIn("## Geometric means", text)

    def test_c2mir_and_node_have_independent_matched_populations(self):
        mib = 1 << 20
        data = {"s1": {
            "a": {"_peak_rss_bytes": {"mir": 4 * mib, "nodejs": 8 * mib, "c2mir": 2 * mib}},
            "b": {"_peak_rss_bytes": {"mir": 16 * mib, "nodejs": 8 * mib, "c2mir": 4 * mib},
                  "_status": {"c2mir": "timeout"}},
        }, "s2": {
            "c": {"_peak_rss_bytes": {"mir": 8 * mib, "nodejs": 0, "c2mir": 16 * mib}},
            "d": {"_peak_rss_bytes": {"mir": 8 * mib, "nodejs": 16 * mib, "c2mir_lambda_vm": mib}},
        }}
        rows = report.memory_rows(data)
        stats = report.peak_stats(rows, "mir", "c2mir")
        self.assertAlmostEqual(stats.geo_bytes / mib, 8)
        self.assertAlmostEqual(stats.geo_ratio, 1)
        self.assertEqual((stats.count, stats.matched, stats.lower), (4, 2, 1))
        table = report.summary_cells(rows, ["mir", "c2mir", "nodejs"])
        self.assertEqual(table[1][3:], ["0.79x", "-20.6%", "2/3", "1.00x", "+0.0%", "1/2"])
        self.assertEqual(table[2][-3:], ["1.00x", "—", "—"])
        self.assertEqual(table[3][-3:], ["4.00x", "+300.0%", "0/1"])
        standalone = report.render({}, rows, "test")
        self.assertIn("RSS / C2MIR", standalone)
        self.assertIn("| s1 | 8.0 MiB (1.00x / 2.00x, 1/2)", standalone)
        self.assertIn("| s2/d | 8.0 MiB (0.50x / —)", standalone)

    def test_memory_only_c2mir_baseline_and_no_overlap(self):
        mib = 1 << 20
        rows = report.memory_rows({"text": {
            "a": {"_raw_bytes": {"lambdajs": 4 * mib, "c2mir": 2 * mib}},
            "b": {"_raw_bytes": {"mir": mib, "c2mir_lambda_vm": 4 * mib}},
        }})
        table = report.summary_cells(rows, ["mir", "lambdajs"], time_ratios={"mir": "3.00x"})
        self.assertNotIn("Node.js", " ".join(table[0]))
        self.assertEqual(table[1][-3:], ["—", "—", "—"])
        self.assertEqual(table[2][-3:], ["2.00x", "+100.0%", "0/1"])
        self.assertIn("4.0 MiB (2.00x)", report.render({}, rows, "test"))
        self.assertNotIn("RSS / C2MIR", report.render({}, rows[1:], "test"))

    def test_zero_timer_does_not_remove_usable_memory(self):
        data = {"awfy": {
            "a": {"mir": 0, "nodejs": 1, "c2mir": 2, "_peak_rss_bytes": {"mir": 4, "nodejs": 8}},
            "b": {"mir": 2, "nodejs": 1, "c2mir": 2, "_peak_rss_bytes": {"mir": 16, "nodejs": 8}},
        }}
        ceiling = gen_overall_result.collect_static_ceiling(data, ["mir", "c2mir"])
        self.assertEqual(ceiling["covered"]["c2mir"], 1)
        self.assertEqual(ceiling["geo"]["c2mir"], 1)
        _, times = gen_overall_result.emit_summary_table(
            lambda line: None, data, ["mir", "nodejs"], "nodejs")
        table = report.summary_cells(report.memory_rows(data), ["mir"], time_ratios=times)
        self.assertEqual(table[1][1:4], ["2.00x (1/2)", "—", "2"])
        self.assertEqual(table[1][-1], "1/2")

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
