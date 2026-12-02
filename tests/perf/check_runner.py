"""Exercise the benchmark runner's success and failure paths."""

import json
import shlex
import sys
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

import test_all
from print_data import capture_table, report
from test_all import Profiler, measure, run_sample, verify_chain

BUILD = Path(sys.argv.pop()).resolve()
CASE = {"id": "hot", "benchmark": "hot_loop", "env": {"THREADS": 1, "ITERS": 1024}}
VALID = (
    "PERF_RESULT bench=hot_loop,provider=libc.so.6,threads=1,iterations_per_worker=1024,"
    "completed_iterations=1024,allocations=1024,frees=1024,requested_bytes=65536,workload_ns=1,peak_rss_kib=1"
)


class CheckRunner(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory(prefix="memhawk-perf-check-")
        self.addCleanup(directory.cleanup)
        self.work = Path(directory.name)

    def run_fixture(
        self,
        command,
        mode=Profiler("fixture", "unprofiled"),
        timeout=5,
        *,
        save_captures=False,
    ):
        path = self.work / "fixture.sh"
        path.write_text(f"#!/bin/sh\n{command}\n")
        path.chmod(0o755)
        return run_sample(
            CASE,
            mode,
            path,
            self.work,
            0,
            False,
            timeout,
            None,
            save_captures=save_captures,
        )

    def test_preload_chain(self):
        wrapper = Path("/example/libmemhawk.so")
        allocator = Path("/example/libjemalloc.so")
        mode = Profiler(
            "chain",
            "sampled",
            library=wrapper,
            backing_library=allocator,
            env={"MALLOC_CONF": "prof:false"},
        )
        _, env = mode.launch(Path("/usr/bin/true"), self.work, {})
        self.assertEqual(env["LD_PRELOAD"], f"{wrapper}:{allocator}")
        self.assertEqual(env["BENCH_EXPECT_ALLOCATOR"], str(wrapper))
        self.assertEqual(env["MALLOC_CONF"], "prof:false")
        with self.assertRaisesRegex(
            ValueError, "backing allocator verification failed"
        ):
            verify_chain(mode, self.work)

    def test_baseline(self):
        result = run_sample(
            CASE,
            Profiler("glibc", "unprofiled"),
            BUILD / "bench_hot_loop",
            self.work,
            0,
            False,
            10,
            None,
        )
        self.assertEqual(result["status"], "ok", result)
        self.assertEqual(result["allocations"], 1024)
        self.assertEqual(result["provider"], "libc.so.6")

    def test_fixed_work_from_one_to_six_workers(self):
        mode = Profiler("glibc", "unprofiled")
        cases = [
            {
                "id": f"mixed-{workers}",
                "benchmark": "mixed",
                "env": {
                    "THREADS": workers,
                    "ITERS": 2_457_600 // workers,
                    "LIVE_CAP": 3840 // workers,
                    "SHARED_SCHEDULE": 1,
                },
            }
            for workers in range(1, 7)
        ]
        results = [
            run_sample(case, mode, BUILD / "bench_mixed", self.work, 0, False, 10, None)
            for case in cases
        ]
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
        result = self.run_fixture(
            f"printf '%s\\n' '{VALID}'", Profiler("extra", "fixture", capture="capture")
        )
        self.assertEqual(result["status"], "failed")
        self.assertIn("missing nonempty capture", result["error"])

    def test_bad_result(self):
        result = self.run_fixture("printf 'PERF_RESULT malformed\n'")
        self.assertEqual(result["status"], "failed")
        self.assertEqual(result["exit_status"], 0)

    def test_timing_statistics_exclude_warmups_and_failures(self):
        modes = ("glibc", "single", "profiled", "failed")
        manifest = {
            "cases": [CASE],
            "unavailable": {},
            "modes": [
                {"name": mode, "version": "", "capability": "fixture", "compare_to": []}
                for mode in modes
            ],
        }
        (self.work / "manifest.json").write_text(json.dumps(manifest))
        successful = {
            "case": "hot",
            "status": "ok",
            "warmup": False,
            "allocations": 1024,
            "peak_rss_kib": 1,
            "output_bytes": 0,
        }
        profiled = dict(
            successful, mode="profiled", workload_ns=1_000_000, capture_ns=2_000_000
        )
        rows = [
            dict(
                successful,
                mode="glibc",
                block=0,
                workload_ns=1_000_000,
                capture_ns=2_000_000,
            ),
            dict(
                successful,
                mode="glibc",
                block=1,
                workload_ns=1_000_000,
                capture_ns=2_000_000,
            ),
            dict(
                successful,
                mode="glibc",
                block=2,
                workload_ns=4_000_000,
                capture_ns=8_000_000,
            ),
            dict(
                successful,
                mode="glibc",
                block=0,
                workload_ns=9_000_000,
                capture_ns=9_000_000,
                warmup=True,
            ),
            dict(successful, mode="glibc", block=3, status="failed"),
            dict(
                successful,
                mode="single",
                block=0,
                workload_ns=1_000_000,
                capture_ns=2_000_000,
                captures=[],
            ),
            dict(profiled, block=0, captures=["sample.1"], output_bytes=1024),
            dict(
                profiled,
                block=1,
                captures=["sample.1", "sample.2", "sample.3"],
                output_bytes=4096,
            ),
            dict(
                profiled, block=2, captures=["sample.1", "sample.2"], output_bytes=9216
            ),
            dict(
                profiled, block=0, warmup=True, captures=["warmup"], output_bytes=8192
            ),
            dict(profiled, block=3, status="failed", captures=[]),
            dict(successful, mode="failed", block=0, status="failed"),
        ]
        (self.work / "runs.jsonl").write_text(
            "".join(json.dumps(row) + "\n" for row in rows)
        )
        summary = report(self.work)
        self.assertIn(
            "| hot | glibc | 3 | 2 | 3 | 1.73205 | 4 | 12 | 3.4641 |", summary
        )
        self.assertIn("| hot | single | 1 | 1 | — | — | 2 | — | — |", summary)
        self.assertIn("| hot | failed | 0 | — | — | — | — | — | — |", summary)
        self.assertIn(
            "| hot | profiled | 3/4 | 1.000 | 2.000 | 1.02 | 0.00 | 2 | 4.00 | 1.00× |",
            summary,
        )
        table = capture_table(self.work, "hot")
        self.assertIn("| glibc | — | 0.00 |", table)
        self.assertIn("| single | 0 | 0.00 |", table)
        self.assertIn("| profiled | 2 | 4.00 |", table)
        self.assertIn("| failed | — | — |", table)

    def test_additional_mode(self):
        result = self.run_fixture(
            f"printf '%s\\n' '{VALID}'; printf fixture > capture",
            Profiler("extra", "fixture", capture="capture"),
            save_captures=True,
        )
        self.assertEqual(result["status"], "ok", result)
        self.assertEqual(result["output_bytes"], 7)
        self.assertEqual(
            (self.work / result["run_dir"] / "capture").read_text(), "fixture"
        )

    def test_captures_are_removed_after_recording_their_sizes(self):
        target = self.work / "outside.dat"
        target.write_text("outside")
        result = self.run_fixture(
            f"ln -s {shlex.quote(str(target))} capture.link && "
            f"printf '%s\\n' '{VALID}' && printf fixture > capture.dat && : > capture.empty",
            Profiler("bytehound", "fixture", capture="capture.*"),
        )
        self.assertEqual(result["status"], "ok", result)
        self.assertEqual(result["captures"], ["capture.dat"])
        self.assertEqual(result["output_bytes"], 7)
        directory = self.work / result["run_dir"]
        self.assertEqual(
            {path.name for path in directory.iterdir()},
            {"stdout.log", "stderr.log", "capture.link"},
        )
        self.assertEqual((directory / "capture.link").readlink(), target)
        self.assertEqual(target.read_text(), "outside")

    def test_timeout(self):
        result = self.run_fixture(
            "printf partial > capture.dat; printf created; sleep 3",
            Profiler("bytehound", "fixture", capture="capture.dat"),
            timeout=0.5,
        )
        self.assertEqual(result["status"], "failed")
        self.assertTrue(result["timed_out"])
        self.assertIn("timed out", result["error"])
        directory = self.work / result["run_dir"]
        self.assertEqual((directory / "stdout.log").read_text(), "created")
        self.assertFalse((directory / "capture.dat").exists())

    def test_physical_cores_respect_affinity_and_count_smt_once(self):
        groups = {"cpu0": "0,2", "cpu1": "1,3", "cpu2": "0,2", "cpu3": "1,3"}
        with patch.object(
            Path,
            "read_text",
            autospec=True,
            side_effect=lambda path: groups.get(path.parent.parent.name, ""),
        ):
            self.assertEqual(test_all.available_physical_cores([0, 2]), 1)
            self.assertEqual(test_all.available_physical_cores([1, 2, 3]), 2)
            self.assertIsNone(test_all.available_physical_cores([0, 4]))
        with patch.object(Path, "read_text", side_effect=OSError):
            self.assertIsNone(test_all.available_physical_cores([0]))

    def test_timeout_skips_only_the_affected_mode_and_case(self):
        executable = self.work / "bench_hot_loop"
        executable.write_text(
            "#!/bin/sh\n"
            'if [ "$SLOW_MODE" = 1 ] && [ "$SLOW_CASE" = 1 ]; then sleep 3; fi\n'
            f"printf '%s\\n' '{VALID}'\n"
        )
        executable.chmod(0o755)
        cases = [CASE | {"env": CASE["env"] | {"SLOW_CASE": 1}}, CASE | {"id": "next"}]
        modes = (
            Profiler("glibc", "unprofiled"),
            Profiler("slow", "fixture", env={"SLOW_MODE": "1"}),
        )
        args = SimpleNamespace(
            seed=1,
            warmups=1,
            repeats=2,
            timeout=0.5,
            stop_after_timeout=True,
            save_captures=False,
        )
        self.assertTrue(measure(cases, modes, self.work, self.work, args))

        rows = [
            json.loads(line)
            for line in (self.work / "runs.jsonl").read_text().splitlines()
        ]
        affected = [
            row for row in rows if (row["case"], row["mode"]) == ("hot", "slow")
        ]
        self.assertEqual(
            [row["status"] for row in affected], ["failed", "skipped", "skipped"]
        )
        self.assertTrue(affected[0]["warmup"] and affected[0]["timed_out"])
        self.assertEqual(sum(row["status"] == "ok" for row in rows), 9)

        manifest = {
            "cases": cases,
            "modes": [test_all.describe(mode) for mode in modes],
            "unavailable": {},
        }
        (self.work / "manifest.json").write_text(json.dumps(manifest))
        summary = report(self.work)
        self.assertIn("| hot | slow | 0/2 |", summary)
        self.assertIn("| hot | slow | 1 | 2 | 0 |", summary)

    def test_wrong_allocator(self):
        fake = self.work / "missing.so"
        mode = Profiler("extra", "fixture", library=fake)
        row = run_sample(
            CASE, mode, BUILD / "bench_hot_loop", self.work, 0, False, 5, None
        )
        self.assertEqual(row["status"], "failed")
        self.assertIn(
            "malloc provider mismatch",
            (self.work / row["run_dir"] / "stderr.log").read_text(),
        )

    def test_memhawk_modes_start_the_profiler(self):
        # The options the runner sends must be fields the profiler knows: a retired
        # field ends the benchmark with status 255 before it prints a result row.
        modes = test_all.profilers(524288)
        for name in ("memhawk-exact", "memhawk-sampled"):
            mode = modes[name]
            if mode.unavailable:
                self.skipTest(f"{name}: {mode.unavailable}")
            result = run_sample(
                CASE, mode, BUILD / "bench_hot_loop", self.work, 0, False, 20, None
            )
            self.assertEqual(result["status"], "ok", result)

    def test_command_output(self):
        self.assertEqual(
            test_all.command_output("printf", "first\\nsecond\\n"), "first\nsecond\n"
        )


if __name__ == "__main__":
    unittest.main()
