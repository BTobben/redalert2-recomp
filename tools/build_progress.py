"""Report Ninja tasks and estimate compile time from timings on this computer."""
import collections
import heapq
import math
import os
from pathlib import Path
import re
import statistics
import subprocess
import sys
import tempfile

STATUS = re.compile(r"^Build \[(\d+)/(\d+)\] (.+)$")


def target(description):
    # CMake's Ninja rules print the output path after the action.
    for marker in (" object ", " executable ", " static library ", " shared library "):
        if marker in description:
            return description.split(marker, 1)[1].replace("\\", "/")
    if description.startswith("Generating "):
        return description.removeprefix("Generating ").split(", ",1)[0].replace("\\", "/")
    return "@" + description


def family(path):
    if re.search(r"(?:^|/)recomp_\d+\.c\.(?:obj|o)$", path):
        return "lift"
    if path.endswith((".obj", ".o")):
        return "object"
    return "link" if path.endswith((".exe", ".a", ".lib", ".so", ".dylib")) or "." not in Path(path).name else "other"


def read_timings(directory):
    durations = {}
    try:
        with (directory / ".ninja_log").open(encoding="utf-8", errors="replace") as log:
            for line in log:
                fields = line.rstrip("\n").split("\t")
                if len(fields) >= 5 and fields[0].isdigit() and fields[1].isdigit():
                    duration = (int(fields[1]) - int(fields[0])) / 1000
                    if duration > 0:
                        durations[fields[3].replace("\\", "/")] = duration
    except OSError:
        pass
    return durations


def remaining_time(pending, timings, observed, jobs):
    if not pending:
        return None
    groups = collections.defaultdict(list)
    for name, duration in timings.items():
        groups[family(name)].append(duration)
    estimates = {kind: statistics.median(values) for kind, values in groups.items() if len(values) >= 2}
    # Recent builds may have been served from a compiler cache or run under
    # a different system load. Compare like tasks on this run to those samples.
    samples, ratios = collections.defaultdict(list), collections.defaultdict(list)
    for name, duration in observed.items():
        kind = family(name)
        samples[kind].append(duration)
        if name in timings:
            ratios[kind].append(duration / timings[name])
    for kind, values in samples.items():
        if len(values) >= 2:
            estimates[kind] = statistics.median(values)
    factors = {kind: statistics.median(values) for kind, values in ratios.items() if len(values) >= 2}
    # Assign the planned compile tasks to worker slots. Dividing the sum by
    # the job count assumes the last long tasks can share idle workers.
    slots = [0.0] * min(jobs, len(pending))
    link_time = 0
    for name in pending:
        kind = family(name)
        factor = factors.get(kind, 1)
        # A different library's link is a poor proxy for the final executable.
        duration = timings.get(name) if kind == "link" else estimates.get(kind)
        # A cache hit can take milliseconds where compilation takes minutes.
        # When rates diverge sharply, use current comparable tasks instead
        # of scaling cache timings. Keep a known long task on a slower run.
        if name in timings:
            if 0.25 <= factor <= 4:
                duration = timings[name] * factor
            elif factor > 4:
                duration = max(timings[name], duration or 0)
        if duration is None:
            # A first-time link can dominate the build. Its time is part of
            # the estimate even when Ninja is still compiling.
            return None
        if kind == "link":
            link_time += duration
        else:
            heapq.heapreplace(slots, slots[0] + duration)
    return max(1, math.ceil(max(slots) + link_time))


def main(args):
    directory = Path(args[0])
    jobs = int(args[2]) if len(args) == 3 and args[1] == "--parallel" else int(
        os.environ.get("CMAKE_BUILD_PARALLEL_LEVEL") or min(4, os.cpu_count() or 1))
    jobs = max(1, jobs)
    command = ["cmake", "--build", str(directory), "--parallel", str(jobs)]
    if not (directory / "build.ninja").is_file():
        return subprocess.call(command)
    # CMake's CONFIGURE_DEPENDS creates an always-dirty glob check. A dry
    # run against build.ninja counts only that check and regeneration. Refresh
    # the real manifest first, then plan and compile the same refreshed graph.
    refreshed = subprocess.run(command + ["--target", "build.ninja"],
                               env=dict(os.environ, NINJA_STATUS="Configure: "))
    if refreshed.returncode:
        return refreshed.returncode
    with tempfile.TemporaryDirectory(prefix="recomp-progress-") as tmp:
        manifest = Path(tmp) / "progress.ninja"
        manifest.write_text("include build.ninja\n", encoding="ascii")
        return run_build(command + ["--", "-f", str(manifest.resolve())], directory, jobs)


def run_build(command, directory, jobs):
    env = dict(os.environ, NINJA_STATUS="Build [%f/%t] ")
    plan = subprocess.run(command + ["-n"], env=env, capture_output=True, text=True, errors="replace")
    matches = [STATUS.match(line) for line in plan.stdout.splitlines()]
    tasks = [target(m[3]) for m in matches if m]
    known_plan = plan.returncode == 0 and bool(tasks) and all(tasks) and len(set(tasks)) == len(tasks)
    pending = dict.fromkeys(tasks)
    history = read_timings(directory)
    completed = set()
    print(f"Compiling with {jobs} parallel job(s).", flush=True)

    def report(done, total):
        eta = None
        if known_plan:
            latest = read_timings(directory) if completed else {}
            observed = {name: latest[name] for name in completed if name in latest}
            eta = remaining_time(pending, history, observed, jobs)
        print(f"Build progress {done}/{total} {eta or 0} {jobs}", flush=True)

    if known_plan:
        report(0, len(tasks))
    with subprocess.Popen(command, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                          text=True, errors="replace") as process:
        for line in process.stdout:
            print(line, end="", flush=True)
            match = STATUS.match(line.rstrip("\r\n"))
            if match:
                name = target(match[3])
                done, total = int(match[1]), int(match[2])
                if name not in pending or total != len(tasks):
                    known_plan = False
                pending.pop(name, None)
                completed.add(name)
                report(done, total)
        return process.wait()


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
