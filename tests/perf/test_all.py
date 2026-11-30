#!/usr/bin/env python3
"""Run a manifest's workload and profiler combinations and preserve each result."""

import argparse
from dataclasses import dataclass, field
import hashlib
import json
import math
import os
from pathlib import Path
import platform
import random
import re
import shutil
import signal
import subprocess
import sys
import threading
import time

from print_data import report

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
TOKEN = re.compile(r"^[a-zA-Z0-9][a-zA-Z0-9_-]*$")
ENV_NAME = re.compile(r"^[A-Z][A-Z0-9_]*$")
BASE_ENV = {"HOME", "PATH", "LD_LIBRARY_PATH", "TMPDIR", "LANG", "TZ", "USER", "LOGNAME"}
RESULT_FIELDS = {
    "threads", "iterations_per_worker", "completed_iterations", "allocations",
    "frees", "requested_bytes", "workload_ns", "peak_rss_kib",
}


@dataclass(frozen=True)
class Profiler:
    name: str
    capability: str
    library: Path | None = None
    command: tuple[str, ...] = ()
    env: dict[str, str] = field(default_factory=dict)
    capture: str = ""
    unavailable: str = ""
    preload: bool = True
    version: str = ""
    compare_to: tuple[str, ...] = ()

    backing_library: Path | None = None

    def launch(self, executable: Path, directory: Path, environment: dict[str, str]):
        env = environment.copy()
        env["BENCH_EXPECT_ALLOCATOR"] = str(self.library) if self.library else "libc"
        if self.library and self.preload:
            env["LD_PRELOAD"] = str(self.library)
            if self.backing_library:
                env["LD_PRELOAD"] += ":" + str(self.backing_library)
        env.update({name: value.replace("{run_dir}", str(directory)) for name, value in self.env.items()})
        command = [value.replace("{run_dir}", str(directory)) for value in self.command]
        return [*command, str(executable)], env


def get_library(variable: str, *defaults: Path) -> tuple[Path | None, str]:
    override = os.environ.get(variable)
    candidates = [Path(override).expanduser()] if override else defaults
    for path in candidates:
        if path.is_file():
            return path.resolve(), ""
    return None, f"{variable}={override} is not a file" if override else f"set {variable} to the library path"


def system_library(variable: str, name: str) -> tuple[Path | None, str]:
    arch = platform.machine()
    return get_library(variable, *(Path(path) / name for path in (
        "/usr/lib", "/usr/lib64", f"/usr/lib/{arch}-linux-gnu",
        "/usr/local/lib", f"/usr/local/lib/{arch}-linux-gnu",
    )))


def command_version(*argv: str) -> str:
    try:
        result = subprocess.run(argv, text=True, capture_output=True, timeout=5)
        return result.stdout.strip().splitlines()[0] if result.returncode == 0 and result.stdout.strip() else ""
    except (OSError, subprocess.TimeoutExpired):
        return ""


def profilers(sampling_interval: int) -> dict[str, Profiler]:
    hawk, hawk_error = get_library("MEMHAWK_LIB", REPO / "out/dev/libmemhawk.so.2.0.00")
    jem, jem_error = system_library("JEMALLOC_LIB", "libjemalloc.so.2")
    tc, tc_error = system_library("TCMALLOC_LIB", "libtcmalloc_and_profiler.so.4")
    bytehound, bytehound_error = system_library("BYTEHOUND_LIB", "libbytehound.so")
    heap_lib, heap_error = system_library("HEAPTRACK_LIB", "heaptrack/libheaptrack_preload.so")
    heap = shutil.which(os.environ.get("HEAPTRACK", "heaptrack"))
    heap_error = heap_error or ("" if heap else "heaptrack executable is unavailable")
    hawk_options = ("logging.main_log=false:logging.log_level=5:unwind.absl=false:unwind.track_depth=32:"
                    "memhawk.dumping_period=1000:memhawk.writers.proto_writer.enabled=true:"
                    "memhawk.writers.proto_writer.filename={run_dir}/capture.binpb")
    jem_options = ("prof:true,prof_active:true,prof_accum:true,prof_final:true,"
                   f"lg_prof_sample:{sampling_interval.bit_length() - 1},prof_bt_max:32,prof_unbias:false,"
                   "abort_conf:true,prof_prefix:{run_dir}/capture")
    return {mode.name: mode for mode in (
        Profiler("glibc", "unprofiled", version=command_version("getconf", "GNU_LIBC_VERSION")),
        Profiler("memhawk-exact", "all-allocation aggregate", hawk,
                 env={"MEMHAWK_OPTS": hawk_options}, capture="capture.binpb", unavailable=hawk_error),
        Profiler("memhawk-sampled", "sampled", hawk,
                 env={"MEMHAWK_OPTS": f"{hawk_options}:memhawk.sampling_interval_bytes={sampling_interval}"},
                 capture="capture.binpb", unavailable=hawk_error,
                 compare_to=("memhawk-exact",)),
        Profiler("memhawk-exact-jemalloc", "all-allocation aggregate", hawk, backing_library=jem,
                 env={"MEMHAWK_OPTS": hawk_options, "MALLOC_CONF": "prof:false"}, capture="capture.binpb",
                 unavailable=hawk_error or jem_error, compare_to=("memhawk-exact", "jemalloc-off")),
        Profiler("memhawk-sampled-jemalloc", "sampled", hawk, backing_library=jem,
                 env={"MEMHAWK_OPTS": f"{hawk_options}:memhawk.sampling_interval_bytes={sampling_interval}",
                      "MALLOC_CONF": "prof:false"}, capture="capture.binpb", unavailable=hawk_error or jem_error,
                 compare_to=("memhawk-sampled", "memhawk-exact-jemalloc", "jemalloc-off", "jemalloc-sampled")),
        Profiler("jemalloc-sampled", "sampled", jem, env={"MALLOC_CONF": jem_options},
                 capture="capture.*.heap", unavailable=jem_error, version=command_version("pkg-config", "--modversion", "jemalloc"),
                 compare_to=("memhawk-sampled", "jemalloc-off")),
        Profiler("jemalloc-off", "unprofiled", jem, env={"MALLOC_CONF": "prof:false"}, unavailable=jem_error),
        Profiler("tcmalloc", "all-allocation aggregate (gperftools)", tc,
                 env={"HEAPPROFILE": "{run_dir}/capture", "HEAP_PROFILE_ALLOCATION_INTERVAL": "1073741824",
                      "HEAP_PROFILE_INUSE_INTERVAL": "104857600", "HEAP_PROFILE_TIME_INTERVAL": "0"},
                 capture="capture.*.heap", unavailable=tc_error, version=command_version("pkg-config", "--modversion", "libtcmalloc"),
                 compare_to=("memhawk-exact", "tcmalloc-off")),
        Profiler("tcmalloc-off", "unprofiled", tc, unavailable=tc_error),
        Profiler("bytehound", "all-allocation events", bytehound,
                 env={"MEMORY_PROFILER_OUTPUT": "{run_dir}/capture.dat", "MEMORY_PROFILER_CULL_TEMPORARY_ALLOCATIONS": "0",
                      "MEMORY_PROFILER_GRAB_BACKTRACES_ON_FREE": "0", "MEMORY_PROFILER_GATHER_MAPS": "0",
                      "MEMORY_PROFILER_USE_SHADOW_STACK": "1", "MEMORY_PROFILER_WRITE_BINARIES_TO_OUTPUT": "0"},
                 capture="capture.dat", unavailable=bytehound_error,
                 version=command_version(str(bytehound.with_name("bytehound")), "--version") if bytehound else "",
                 compare_to=("memhawk-exact",)),
        Profiler("heaptrack", "all-allocation events", heap_lib,
                 command=(heap or "heaptrack", "--raw", "--output", "{run_dir}/capture"), capture="capture.raw.*",
                 preload=False, unavailable=heap_error, version=command_version(heap or "heaptrack", "--version"),
                 compare_to=("memhawk-exact",)),
    )}


def describe(mode: Profiler) -> dict:
    library = mode.library
    return {"name": mode.name, "capability": mode.capability, "version": mode.version,
            "library": str(library) if library else None, "command_prefix": mode.command,
            "sha256": file_digest(library) if library else None, "compare_to": mode.compare_to,
            "backing_library": str(mode.backing_library) if mode.backing_library else None,
            "backing_sha256": file_digest(mode.backing_library) if mode.backing_library else None,
            "options": mode.env, "capture": mode.capture}


def read_manifest(path: Path, selected: list[str]) -> list[dict]:
    manifest = json.loads(path.read_text())
    if manifest.get("version") != 1 or not isinstance(manifest.get("cases"), list):
        raise ValueError("manifest requires version 1 and a case list")
    cases = {}
    for case in manifest["cases"]:
        name, benchmark, env = case["id"], case["benchmark"], case["env"]
        if not TOKEN.fullmatch(name) or not TOKEN.fullmatch(benchmark) or name in cases:
            raise ValueError(f"invalid or duplicate case ID: {name!r}")
        if "scale_group" in case and not TOKEN.fullmatch(case["scale_group"]):
            raise ValueError(f"{name}: invalid scale group")
        reserved = ("LD_", "MEMORY_PROFILER_", "HEAP_PROFILE_")
        if not isinstance(env, dict) or any(
            not ENV_NAME.fullmatch(key) or key.startswith(reserved) or
            key in BASE_ENV | {"MALLOC_CONF", "MEMHAWK_OPTS", "HEAPPROFILE", "BENCH_EXPECT_ALLOCATOR"} or
            type(value) is not int or value < 0 for key, value in env.items()
        ):
            raise ValueError(f"{name}: workload settings require unreserved environment names and nonnegative integers")
        cases[name] = case
    unknown = set(selected) - cases.keys()
    if unknown or not cases:
        raise ValueError(f"invalid case selection: {sorted(unknown)}")
    return [case for name, case in cases.items() if not selected or name in selected]


def parse_result(stdout: str, bench: str) -> dict:
    prefix = "PERF_RESULT "
    rows = [line[len(prefix):] for line in stdout.splitlines() if line.startswith(prefix)]
    if len(rows) != 1:
        raise ValueError(f"expected one workload result, received {len(rows)}")
    fields = [item.split("=", 1) for item in rows[0].split(",")]
    result = dict(fields)
    if (len(result) != len(fields) or set(result) != RESULT_FIELDS | {"bench", "provider"} or
            result["bench"] != bench or not result["provider"]):
        raise ValueError("invalid workload result schema or benchmark name")
    result.update({key: int(result[key]) for key in RESULT_FIELDS})
    if any(result[key] <= 0 for key in RESULT_FIELDS) or (
            result["completed_iterations"] != result["threads"] * result["iterations_per_worker"]
    ):
        raise ValueError("nonpositive counters or incomplete workload")
    return result


def clean_env() -> dict[str, str]:
    return {name: value for name, value in os.environ.items() if name in BASE_ENV or name.startswith("LC_")}


def run_sample(case: dict, mode: Profiler, executable: Path, output: Path, block: int,
               warmup: bool, timeout: float, reference: dict | None) -> dict:
    phase = "warmup" if warmup else "measured"
    directory = output / case["id"] / phase / f"{block:03}" / mode.name
    directory.mkdir(parents=True)
    env = clean_env() | {name: str(value) for name, value in case["env"].items()}
    argv, env = mode.launch(executable, directory, env)
    row = {"case": case["id"], "mode": mode.name, "block": block, "warmup": warmup,
           "run_dir": str(directory.relative_to(output)), "command": argv, "status": "failed"}
    try:
        with (directory / "stdout.log").open("wb") as stdout, (directory / "stderr.log").open("wb") as stderr:
            start = time.perf_counter_ns()
            with subprocess.Popen(argv, cwd=directory, env=env, stdout=stdout, stderr=stderr,
                                  start_new_session=True) as process:
                killed = threading.Event()

                def kill_group() -> None:
                    try:
                        os.killpg(process.pid, signal.SIGKILL)
                        killed.set()
                    except ProcessLookupError:
                        pass

                clock = threading.Timer(timeout, kill_group)
                clock.start()
                try:
                    status = process.wait()
                    row["capture_ns"] = time.perf_counter_ns() - start
                except BaseException:
                    kill_group()
                    process.wait()
                    raise
                finally:
                    clock.cancel()
                    clock.join()
            row["exit_status"] = status
        if killed.is_set():
            raise ValueError(f"capture timed out after {timeout:g} seconds")
        if status != 0:
            raise ValueError(f"process exited {status}")
        result = parse_result((directory / "stdout.log").read_text(errors="replace"), case["benchmark"])
        captures = sorted(path for path in directory.glob(mode.capture)
                          if path.is_file() and path.stat().st_size > 0) if mode.capture else []
        if mode.capture and not captures:
            raise ValueError(f"missing nonempty capture matching {mode.capture}")
        if mode.name == "jemalloc-sampled":
            with captures[-1].open() as profile:
                header, totals = profile.readline().strip(), profile.readline().strip()
            count = re.fullmatch(r"t\*: \d+: \d+ \[(\d+): \d+\]", totals)
            expected_lg = re.search(r"lg_prof_sample:(\d+)", mode.env["MALLOC_CONF"])
            if not count or header != f"heap_v2/{1 << int(expected_lg[1])}":
                raise ValueError("invalid jemalloc sample interval or cumulative counts")
            row["observed_samples"] = int(count[1])
        if reference:
            require_matching_work(reference, result)
        row.update(result, status="ok", captures=[path.name for path in captures],
                   output_bytes=sum(path.stat().st_size for path in captures))
    except (OSError, ValueError, subprocess.TimeoutExpired) as error:
        row["error"] = str(error)
    return row


def require_matching_work(reference: dict, result: dict) -> None:
    for name in RESULT_FIELDS - {"workload_ns", "peak_rss_kib"}:
        if reference[name] != result[name]:
            raise ValueError(f"{name}: workload returned {result[name]}, expected {reference[name]}")


def verify_chain(mode: Profiler, output: Path) -> list[str]:
    directory = output / "preflight" / mode.name
    directory.mkdir(parents=True)
    argv, env = mode.launch(Path("/usr/bin/true"), directory, clean_env())
    probe = subprocess.run(argv, cwd=directory, env=env | {"LD_DEBUG": "bindings"}, capture_output=True,
                           text=True, timeout=30)
    pattern = (rf"binding file {re.escape(str(mode.library))} .*? to {re.escape(str(mode.backing_library))}"
               r" .*?normal symbol .(malloc|free|calloc|realloc)'")
    bindings = sorted(set(re.findall(pattern, probe.stderr)))
    (directory / "bindings.log").write_text(probe.stderr)
    if probe.returncode or bindings != ["calloc", "free", "malloc", "realloc"]:
        raise ValueError(f"{mode.name}: backing allocator verification failed; see {directory}/bindings.log")
    return bindings


def measure(cases, modes, build, output, args):
    rng = random.Random(args.seed)
    expected = {}
    failed = False
    with (output / "runs.jsonl").open("w") as results:
        for case in cases:
            for phase, blocks in ((True, args.warmups), (False, args.repeats)):
                order = list(modes)
                rng.shuffle(order)
                for block in range(blocks):
                    # Rotate a shuffled order so each mode visits each position.
                    start = block % len(order)
                    for mode in order[start:] + order[:start]:
                        executable = build / f"bench_{case['benchmark']}"
                        row = run_sample(case, mode, executable, output, block, phase, args.timeout,
                                         expected.get(case["id"]))
                        if row["status"] == "ok":
                            expected.setdefault(case["id"], row)
                        else:
                            failed = True
                            print(f"{case['id']} [{mode.name}] {row['error']} ({row['run_dir']})", file=sys.stderr)
                        results.write(json.dumps(row) + "\n")
                        results.flush()
            print(f"{case['id']}: finished", flush=True)
    return failed


def cpu_policy_values(attribute: str) -> list[str]:
    values = set()
    for path in Path("/sys/devices/system/cpu/cpufreq").glob(f"policy*/{attribute}"):
        try:
            values.add(path.read_text().strip())
        except OSError:
            # Policy files are optional and may disappear when a CPU goes offline.
            continue
    return sorted(values)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build_dir", nargs="?", type=Path, default=REPO / "out/build/ReleaseWithTests/tests/perf")
    parser.add_argument("--manifest", type=Path, default=HERE / "campaign.json")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--mode", action="append", default=[], help="select a required mode; repeat to select multiple")
    parser.add_argument("--case", action="append", default=[], help="select a manifest case; repeat for more")
    parser.add_argument("--warmups", type=int, default=3, help="warm-up runs per case and mode (default: %(default)s)")
    parser.add_argument("--runs", "--repeats", dest="repeats", type=int, default=20,
                        help="measured runs per case and mode (default: %(default)s)")
    parser.add_argument("--min-pairs", type=int)
    parser.add_argument("--timeout", type=float, default=300)
    parser.add_argument("--seed", type=int, default=20261127)
    parser.add_argument("--sampling-interval-bytes", type=int, default=524288)
    args = parser.parse_args()
    if args.warmups < 0 or args.repeats < 1 or not math.isfinite(args.timeout) or args.timeout <= 0:
        parser.error("warmups must be nonnegative, runs and timeout positive")
    min_pairs = args.min_pairs if args.min_pairs is not None else math.ceil(args.repeats * 0.8)
    if not 1 <= min_pairs <= args.repeats:
        parser.error("--min-pairs must be between 1 and --runs")

    try:
        cases = read_manifest(args.manifest, args.case)
        if not 1 <= args.sampling_interval_bytes <= 0xffffffff:
            raise ValueError("sampling interval must fit a positive uint32")
        if (not args.mode or "jemalloc-sampled" in args.mode) and args.sampling_interval_bytes.bit_count() != 1:
            raise ValueError("jemalloc needs a power-of-two sampling interval")
        available = profilers(args.sampling_interval_bytes)
        unknown = set(args.mode) - available.keys()
        if unknown:
            raise ValueError(f"unknown modes: {', '.join(sorted(unknown))}")
        for name in args.mode:
            if available[name].unavailable:
                raise ValueError(f"{name}: {available[name].unavailable}")
        modes = [mode for name, mode in available.items()
                 if not mode.unavailable and (not args.mode or name == "glibc" or name in args.mode)]
        build = args.build_dir.resolve()
        for case in cases:
            path = build / f"bench_{case['benchmark']}"
            if not path.is_file() or not os.access(path, os.X_OK):
                raise ValueError(f"missing benchmark executable: {path}")
        output = args.output.resolve()
        output.mkdir(parents=True, exist_ok=False)
        for mode in available.values():
            if mode.unavailable:
                print(f"{mode.name}: {mode.unavailable}", file=sys.stderr)
        os_release = platform.freedesktop_os_release()
        cpu = next((line.split(":", 1)[1].strip() for line in Path("/proc/cpuinfo").read_text().splitlines()
                    if line.startswith("model name")), platform.processor())
        chains = {mode.name: verify_chain(mode, output) for mode in modes if mode.backing_library}
        metadata = {
            "verified_backing_symbols": chains,
            "kernel": platform.release(), "os": os_release.get("PRETTY_NAME"), "cpu": cpu,
            "affinity": sorted(os.sched_getaffinity(0)), "cases": cases, "repeats": args.repeats,
            "warmups": args.warmups, "min_pairs": min_pairs, "timeout_sec": args.timeout, "order_seed": args.seed,
            "revision": command_version("git", "-C", str(REPO), "rev-parse", "HEAD"),
            "working_tree": subprocess.check_output(["git", "-C", str(REPO), "status", "--porcelain"], text=True),
            "build": build_information(build, cases),
            "power_governors": cpu_policy_values("scaling_governor"),
            "energy_performance_preferences": cpu_policy_values("energy_performance_preference"),
            "output_filesystem": command_version("stat", "-f", "-c", "%T", str(output)),
            "executables": {name: file_digest(build / f"bench_{name}")
                            for name in sorted({case["benchmark"] for case in cases})},
            "modes": [describe(mode) for mode in modes],
            "unavailable": {mode.name: mode.unavailable for mode in available.values() if mode.unavailable},
        }
        (output / "manifest.json").write_text(json.dumps(metadata, indent=2) + "\n")
        failed = measure(cases, modes, build, output, args)
        summary = report(output)
        (output / "summary.md").write_text(summary)
        print(summary, end="")
        return int(failed)
    except (OSError, ValueError, KeyError, TypeError) as error:
        parser.exit(2, f"benchmark: {error}\n")


def file_digest(path: Path) -> str:
    with path.open("rb") as source:
        return hashlib.file_digest(source, "sha256").hexdigest()


def build_information(build: Path, cases: list[dict]) -> dict:
    root = next((path for path in [build, *build.parents] if (path / "CMakeCache.txt").is_file()), None)
    if root is None:
        return {}
    cache = (root / "CMakeCache.txt").read_text().splitlines()
    settings = [line for line in cache if line.startswith(
        ("CMAKE_CXX_COMPILER:", "CMAKE_CXX_FLAGS:", "CMAKE_CXX_FLAGS_RELWITHDEBINFO:", "CMAKE_BUILD_TYPE:"))]
    compiler = next((line.partition("=")[2] for line in settings if line.startswith("CMAKE_CXX_COMPILER:")), "")
    database = root / "compile_commands.json"
    benchmarks = {f"bench_{case['benchmark']}.cpp" for case in cases}
    commands = [entry["command"] for entry in json.loads(database.read_text())
                if Path(entry["file"]).name in benchmarks] if database.is_file() else []
    return {"cache": settings, "compiler_version": command_version(compiler, "--version") if compiler else "",
            "compile_commands": commands}


if __name__ == "__main__":
    sys.exit(main())
