"""Build the Windows host, recovering its generated cache and MSVC heap failures."""

import argparse
import ctypes
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys


class WindowsMemoryStatus(ctypes.Structure):
    _fields_ = [
        ("length", ctypes.c_uint32),
        ("load", ctypes.c_uint32),
        ("physical_total", ctypes.c_uint64),
        ("physical_available", ctypes.c_uint64),
        ("commit_total", ctypes.c_uint64),
        ("commit_available", ctypes.c_uint64),
        ("virtual_total", ctypes.c_uint64),
        ("virtual_available", ctypes.c_uint64),
        ("extended_available", ctypes.c_uint64),
    ]


def build_jobs():
    status = WindowsMemoryStatus()
    status.length = ctypes.sizeof(status)
    if not ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(status)):
        return 1
    gib = 1024 ** 3
    available = min(status.physical_available, status.commit_available)
    return max(1, min(8, os.cpu_count() or 1, (available - gib) // (2 * gib)))


def read_cache(path):
    if not path.is_file():
        return {}
    values = {}
    for line in path.read_text(encoding="utf-8-sig", errors="replace").splitlines():
        key_type, _, value = line.partition("=")
        key, separator, _ = key_type.partition(":")
        if separator and not key.startswith(("//", "#")):
            values[key] = value
    return values


def same_location(recorded, current):
    return bool(recorded) and os.path.normcase(str(Path(recorded).resolve())) == os.path.normcase(str(current.resolve()))


def repair_cache(build, root, toolkit):
    values = read_cache(build / "CMakeCache.txt")
    if not values and not (build / "build.ninja").exists():
        return values
    if (same_location(values.get("CMAKE_CACHEFILE_DIR"), build)
            and same_location(values.get("CMAKE_HOME_DIRECTORY"), root)
            and same_location(values.get("PCRECOMP"), toolkit)):
        return values
    print("Recreating the generated build cache for this folder and toolkit.", flush=True)
    (build / "CMakeCache.txt").unlink(missing_ok=True)
    if (build / "CMakeFiles").is_dir():
        shutil.rmtree(build / "CMakeFiles")
    (build / "build.ninja").unlink(missing_ok=True)
    return values


HEAP_ERROR = re.compile(rb"\b(?:fatal )?error C(?:1002|1060):", re.IGNORECASE)
HEAP_CHUNK = re.compile(rb"\b(recomp_[0-9]+\.c)\(\d+\)\s*:\s*(?:fatal )?error C(?:1002|1060):", re.IGNORECASE)
CHUNK_NAME = re.compile(r"recomp_[0-9]+\.c")


def compile_once(jobs, env):
    command = [os.environ.get("COMSPEC", "cmd.exe"), "/d", "/c", "build.cmd", "--parallel", str(jobs)]
    chunks = set()
    heap_error = False
    with subprocess.Popen(command, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT) as process:
        assert process.stdout is not None
        for line in process.stdout:
            match = HEAP_CHUNK.search(line)
            if match:
                chunks.add(match.group(1).decode("ascii").lower())
            if HEAP_ERROR.search(line):
                heap_error = True
            sys.stdout.buffer.write(line)
            sys.stdout.buffer.flush()
        return process.wait(), heap_error, chunks


def build_host(build, target, toolkit):
    values = repair_cache(build, Path.cwd(), toolkit)
    fallback = {part for part in values.get("GEN_LOW_MEMORY_CHUNKS", "").split(";") if CHUNK_NAME.fullmatch(part)}
    env = dict(os.environ, BUILD_DIR=str(build), PCRECOMP=str(toolkit), RA2_BUILD_PYTHON=sys.executable)
    jobs = build_jobs()
    print(f"Compiling with {jobs} parallel job(s).", flush=True)
    # First retry limits memory pressure. A persistent heap error then lowers
    # optimisation for only the generated files named by the compiler.
    for _ in range(5):
        env["CMAKE_ARGS"] = f'-DRA2_TARGET={target} "-DGEN_LOW_MEMORY_CHUNKS={";".join(sorted(fallback))}"'
        code, heap_error, chunks = compile_once(jobs, env)
        if code == 0 or not heap_error:
            return code
        if jobs > 1:
            print("MSVC ran out of heap space. Retrying with one compiler job.", flush=True)
            jobs = 1
            continue
        additions = chunks - fallback
        if not additions:
            return code
        fallback.update(additions)
        print("Retrying with lower optimisation for " + ", ".join(sorted(additions)) + ".", flush=True)
    return code


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path, choices=(Path("build"), Path("build-game")))
    parser.add_argument("target", choices=("gamemd", "game"))
    args = parser.parse_args()
    return build_host(args.build, args.target, Path(os.environ["PCRECOMP"]).resolve())


if __name__ == "__main__":
    sys.exit(main())
