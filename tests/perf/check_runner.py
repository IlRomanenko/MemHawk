"""Exercise the benchmark runner's success and failure paths."""

from pathlib import Path
import json
import sys
import tempfile
import unittest

from print_data import report
from test_all import Profiler, run_sample, verify_chain

BUILD = Path(sys.argv.pop()).resolve()
CASE = {"id": "hot", "benchmark": "hot_loop", "env": {"THREADS": 1, "ITERS": 1024}}
VALID = ("PERF_RESULT bench=hot_loop,provider=libc.so.6,threads=1,iterations_per_worker=1024,"
         "completed_iterations=1024,allocations=1024,frees=1024,requested_bytes=65536,workload_ns=1,peak_rss_kib=1")


class CheckRunner(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory(prefix="memhawk-perf-check-")
        self.addCleanup(directory.cleanup)
        self.work = Path(directory.name)

    def run_fixture(self, command, mode=Profiler("fixture", "unprofiled"), timeout=5):
        path = self.work / "fixture.sh"
        path.write_text(f"#!/bin/sh\n{command}\n")
        path.chmod(0o755)
        return run_sample(CASE, mode, path, self.work, 0, False, timeout, None)

    def test_preload_chain(self):
        wrapper = Path("/example/libmemhawk.so")
        allocator = Path("/example/libjemalloc.so")
        mode = Profiler("chain", "sampled", library=wrapper, backing_library=allocator,
                        env={"MALLOC_CONF": "prof:false"})
        _, env = mode.launch(Path("/usr/bin/true"), self.work, {})
        self.assertEqual(env["LD_PRELOAD"], f"{wrapper}:{allocator}")
        self.assertEqual(env["BENCH_EXPECT_ALLOCATOR"], str(wrapper))
        self.assertEqual(env["MALLOC_CONF"], "prof:false")
        with self.assertRaisesRegex(ValueError, "backing allocator verification failed"):
            verify_chain(mode, self.work)

    def test_baseline(self):
        result = run_sample(CASE, Profiler("glibc", "unprofiled"), BUILD / "bench_hot_loop",
                            self.work, 0, False, 10, None)
        self.assertEqual(result["status"], "ok", result)
        self.assertEqual(result["allocations"], 1024)
        self.assertEqual(result["provider"], "libc.so.6")

    def test_fixed_work_from_one_to_six_workers(self):
        mode = Profiler("glibc", "unprofiled")
        cases = [{"id": f"mixed-{workers}", "benchmark": "mixed",
                  "env": {"THREADS": workers, "ITERS": 2_457_600 // workers,
                          "LIVE_CAP": 3840 // workers, "SHARED_SCHEDULE": 1}}
                 for workers in range(1, 7)]
        results = [run_sample(case, mode, BUILD / "bench_mixed", self.work, 0, False, 10, None)
                   for case in cases]
        for result in results:
            self.assertEqual(result["status"], "ok", result)
        for field in ("allocations", "frees", "requested_bytes"):
            self.assertEqual(len({result[field] for result in results}), 1, field)

    def test_nonzero_exit_with_valid_row(self):
        result = self.run_fixture(f"printf '%s\\n' '{VALID}'; exit 42")
        self.assertEqual(result["status"], "failed")
        self.assertEqual(result["exit_status"], 42)
        self.assertEqual(result["error"], "process exited 42")

    def test_missing_capture(self):
        result = self.run_fixture(f"printf '%s\\n' '{VALID}'", Profiler("extra", "fixture", capture="capture"))
        self.assertEqual(result["status"], "failed")
        self.assertIn("missing nonempty capture", result["error"])

    def test_bad_result(self):
        result = self.run_fixture("printf 'PERF_RESULT malformed\n'")
        self.assertEqual(result["status"], "failed")
        self.assertEqual(result["exit_status"], 0)

    def test_timing_statistics_exclude_warmups_and_failures(self):
        modes = ("glibc", "single", "failed")
        manifest = {"cases": [CASE], "unavailable": {}, "modes": [
            {"name": mode, "version": "", "capability": "fixture", "compare_to": []}
            for mode in modes
        ]}
        (self.work / "manifest.json").write_text(json.dumps(manifest))
        successful = {"case": "hot", "status": "ok", "warmup": False,
                      "allocations": 1024, "peak_rss_kib": 1, "output_bytes": 0}
        rows = [
            dict(successful, mode="glibc", block=0, workload_ns=1_000_000, capture_ns=2_000_000),
            dict(successful, mode="glibc", block=1, workload_ns=1_000_000, capture_ns=2_000_000),
            dict(successful, mode="glibc", block=2, workload_ns=4_000_000, capture_ns=8_000_000),
            dict(successful, mode="glibc", block=0, workload_ns=9_000_000, capture_ns=9_000_000, warmup=True),
            dict(successful, mode="glibc", block=3, status="failed"),
            dict(successful, mode="single", block=0, workload_ns=1_000_000, capture_ns=2_000_000),
            dict(successful, mode="failed", block=0, status="failed"),
        ]
        (self.work / "runs.jsonl").write_text("".join(json.dumps(row) + "\n" for row in rows))
        summary = report(self.work)
        self.assertIn("| hot | glibc | 3 | 2 | 3 | 1.73205 | 4 | 12 | 3.4641 |", summary)
        self.assertIn("| hot | single | 1 | 1 | — | — | 2 | — | — |", summary)
        self.assertIn("| hot | failed | 0 | — | — | — | — | — | — |", summary)

    def test_additional_mode(self):
        result = self.run_fixture(f"printf '%s\\n' '{VALID}'; printf fixture > capture",
                                  Profiler("extra", "fixture", capture="capture"))
        self.assertEqual(result["status"], "ok", result)
        self.assertEqual(result["output_bytes"], 7)

    def test_timeout(self):
        result = self.run_fixture("sleep 3", timeout=0.1)
        self.assertEqual(result["status"], "failed")
        self.assertIn("timed out", result["error"])

    def test_wrong_allocator(self):
        fake = self.work / "missing.so"
        mode = Profiler("extra", "fixture", library=fake)
        row = run_sample(CASE, mode, BUILD / "bench_hot_loop", self.work, 0, False, 5, None)
        self.assertEqual(row["status"], "failed")
        self.assertIn("malloc provider mismatch", (self.work / row["run_dir"] / "stderr.log").read_text())


if __name__ == "__main__":
    unittest.main()
