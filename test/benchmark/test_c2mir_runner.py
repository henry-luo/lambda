"""Native C2MIR coverage and spelling fixture validation."""
from pathlib import Path
import json
import subprocess
import tempfile
import unittest

import run_benchmarks as registry
import run_c2mir_benchmarks as c2mir


class C2MirRunnerTests(unittest.TestCase):
    def test_text_coverage(self):
        entries = registry.build_benchmark_list(["text"], [])
        self.assertEqual({entry["name"] for entry in entries}, set(dict(c2mir.SUITES["text"])))
        for entry in entries:
            self.assertIsNotNone(c2mir.port_source("text", entry["name"]))

    @unittest.skipUnless(c2mir.C2M.is_file(), "requires the native C2MIR driver")
    def test_spelling_timer_and_offsets(self):
        source = c2mir.port_source("text", "spelling")
        command = c2mir.build_command(source)
        root = c2mir.PROJECT_ROOT
        (root / "temp").mkdir(exist_ok=True)
        with tempfile.TemporaryDirectory(dir=root / "temp") as directory:
            for name in ("lmd/package/doc/spelling/data/en-US.dict",
                         "test/benchmark/text/spelling_document.txt",
                         "test/benchmark/text/spelling_expected.json"):
                target = Path(directory) / name
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_bytes((root / name).read_bytes())
            result = subprocess.run(command, cwd=directory, capture_output=True, text=True, check=True)
            self.assertEqual(len(c2mir.TIMING_RE.findall(result.stdout)), 1)
            self.assertGreater(c2mir.parse_timing(result.stdout), 0)
            self.assertEqual(c2mir.strip_timing(result.stdout),
                             (source.parent.parent / "spelling.txt").read_text().strip())

            # Keep counts and words unchanged. A displaced issue must still fail.
            expected = Path(directory) / "test/benchmark/text/spelling_expected.json"
            issues = json.loads(expected.read_text())
            issues[-1]["end"] += 1
            expected.write_text(json.dumps(issues))
            result = subprocess.run(command, cwd=directory, capture_output=True, text=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertIsNone(c2mir.parse_timing(result.stdout))
