#!/usr/bin/env python3
"""
Run the CoFre artifact: build, download traces, simulate, and plot.

Usage (normally called through run_local.sh or run_slurm.sh):
    ./run_artifact.py {basic | extended | full} [--jobs N] [--step STEP]

    basic    -> Fig. 6
    extended -> Figs. 6, 9 and 13
    full     -> Figs. 6, 9, 10, 12 and 13

Steps:
    build     copy the sources to <results>/champsim and build the binaries
    fetch     download and extract the traces to <results>/traces
    simulate  run the simulations (all traces, or one with --trace-index)
    report    parse the outputs and plot the figures in <results>/figures
    all       build, fetch (unless --traces-dir is given), simulate and
              report (default)

Resuming: each simulation writes <results>/output/<config>/<trace>.out.tmp
and renames it to .out only when ChampSim finishes successfully. Finished
simulations are skipped, so running the same command again after an
interruption continues where it stopped.
"""

import argparse
import hashlib
import os
import shutil
import subprocess
import sys
import tarfile
import urllib.request
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import build_champsim as build

SOURCE = Path(__file__).resolve().parent
# CVP_server.tar, split into parts below the 2 GB limit of GitHub release files.
TRACES_URL = "https://github.com/pAbellan-arch/CoFre/releases/download/traces/CVP_server.tar.part-{:02d}"
TRACES_PARTS = 5
MODE_FIGURES = {"basic": ["6"], "extended": ["6", "9", "13"], "full": ["6", "9", "10", "12", "13"]}
WARMUP = 10_000_000
# Every trace is simulated for at most 90M instructions after warmup;
# shorter traces stop at the end of the trace.
SIMULATION = 90_000_000
COMPLETED = "ChampSim completed all CPUs"


def read_manifest():
    """Return the (trace, md5) rows of traces.tsv."""
    lines = (SOURCE / "traces.tsv").read_text().splitlines()
    return [tuple(line.split("\t")) for line in lines if line and not line.startswith("#")]


def binaries(mode):
    return [build.binary_name(policy, geometry) for policy, geometry in build.preset_configs(mode)]


def build_step(mode, results):
    work = results / "champsim"
    if all((work / "bin" / name).exists() for name in binaries(mode)):
        print(f"Binaries for '{mode}' already built in {work}/bin")
        return
    shutil.copytree(SOURCE, work, dirs_exist_ok=True,
                    ignore=shutil.ignore_patterns(".git", "bin", "__pycache__"))
    subprocess.run([sys.executable, "build_champsim.py", "--preset", mode], cwd=work, check=True)


def md5_of(path):
    digest = hashlib.md5()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def fetch_traces(rows, destination):
    """Download the trace archive, extract it, and check the md5 of each trace."""
    if all((destination / trace).exists() for trace, _ in rows):
        print(f"Traces already in {destination}")
        return
    destination.mkdir(parents=True, exist_ok=True)
    archive = destination / "CVP_server.tar"
    print("Downloading the traces (8.1 GB) ...", flush=True)
    with open(archive, "wb") as f:
        for part in range(TRACES_PARTS):
            with urllib.request.urlopen(TRACES_URL.format(part)) as response:
                shutil.copyfileobj(response, f)
    with tarfile.open(archive) as tar:
        tar.extractall(destination, filter="data")
    archive.unlink()
    for trace, md5 in rows:
        if md5_of(destination / trace) != md5:
            sys.exit(f"md5 mismatch for {trace}: delete {destination} and run again")


def output_path(results, binary, trace):
    return results / "output" / binary / f"{trace}.out"


def is_done(path):
    return path.exists() and COMPLETED in path.read_text(errors="replace")


def simulate_one(results, binary, trace_path):
    """Run one simulation; return an error message or None."""
    out = output_path(results, binary, trace_path.name)
    out.parent.mkdir(parents=True, exist_ok=True)
    tmp = out.with_name(out.name + ".tmp")
    command = [str(results / "champsim" / "bin" / binary), "--warmup_instructions", str(WARMUP),
               "--simulation_instructions", str(SIMULATION), str(trace_path)]
    with open(tmp, "w") as f:
        code = subprocess.run(command, stdout=f, stderr=subprocess.STDOUT).returncode
    if code != 0 or not is_done(tmp):
        return f"{binary} {trace_path.name}: exit code {code}, see {tmp}"
    tmp.rename(out)
    return None


def simulate(mode, results, trace_paths, jobs):
    """Run the unfinished (binary, trace) simulations; return the failures."""
    pending = [(binary, trace) for trace in trace_paths for binary in binaries(mode)
               if not is_done(output_path(results, binary, trace.name))]
    failures = []
    with ThreadPoolExecutor(max_workers=jobs) as pool:
        futures = [pool.submit(simulate_one, results, binary, trace) for binary, trace in pending]
        for done, future in enumerate(futures, 1):
            error = future.result()
            if error:
                failures.append(error)
            print(f"[{done}/{len(pending)}] {'FAILED ' + error if error else 'ok'}", flush=True)
    return failures


def report(mode, results):
    output = results / "output"
    expected = [output_path(results, b, t) for t, _ in read_manifest() for b in binaries(mode)]
    missing = sum(not path.exists() for path in expected)
    if missing:
        sys.exit(f"{missing} of {len(expected)} simulations are not finished; run the simulations again")
    parsed = results / "parsed"
    subprocess.run([sys.executable, str(SOURCE / "parse_results.py"), "-o", str(output),
                    "-r", str(parsed)], check=True)
    subprocess.run([sys.executable, str(SOURCE / "plot_figures.py"), str(parsed / "output_parse_results.csv"),
                    "--figures", *MODE_FIGURES[mode], "--output-dir", str(results / "figures")], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("mode", choices=MODE_FIGURES)
    parser.add_argument("--step", choices=["all", "build", "fetch", "simulate", "report"], default="all")
    parser.add_argument("--jobs", type=int, default=os.cpu_count(),
                        help="simulations run in parallel (default: all cores)")
    parser.add_argument("--results", type=Path, default=Path("/results"),
                        help="output directory (default: /results, mounted by the run scripts)")
    parser.add_argument("--traces-dir", type=Path,
                        help="use traces already on disk instead of downloading them")
    parser.add_argument("--trace-index", type=int,
                        help="simulate only the trace in this line of traces.tsv (0-based)")
    args = parser.parse_args()

    results = args.results.resolve()
    manifest = read_manifest()
    traces_dir = args.traces_dir or results / "traces"
    failures = []

    if args.step in ("all", "build"):
        build_step(args.mode, results)

    if args.step == "fetch" or (args.step == "all" and not args.traces_dir):
        fetch_traces(manifest, traces_dir)

    if args.step in ("all", "simulate"):
        rows = [manifest[args.trace_index]] if args.trace_index is not None else manifest
        failures = simulate(args.mode, results, [traces_dir / trace for trace, _ in rows], args.jobs)

    if failures:
        sys.exit(f"{len(failures)} simulations failed:\n" + "\n".join(failures)
                 + "\nRun the same command again to retry them.")

    if args.step in ("all", "report"):
        report(args.mode, results)
        print(f"Figures written to {results / 'figures'}")


if __name__ == "__main__":
    main()
