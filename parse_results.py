#!/usr/bin/env python3
"""
Parse the ChampSim .out files of an output directory into one CSV.

Each subdirectory of OUTPUT_DIR that contains .out files is one configuration
(its relative path is the config_name). One row is written per .out file with
the metrics used by plot_figures.py:

    config_name, trace, instructions, cycles, ipc, l1btb_mpki, l2btb_mpki

Usage:
    python3 parse_results.py -o OUTPUT_DIR -r RESULTS_DIR

The CSV is written to RESULTS_DIR/<name of OUTPUT_DIR>_parse_results.csv.
Files that do not contain all the metrics (e.g. unfinished simulations) are
reported and skipped.
"""

import argparse
import csv
import os
import re
from pathlib import Path

CSV_COLUMNS = ['config_name', 'trace', 'instructions', 'cycles', 'ipc', 'l1btb_mpki', 'l2btb_mpki']

NUMBER = r'([-+]?\d*\.?\d+(?:[eE][-+]?\d+)?)'
FINISHED = re.compile(r'Finished CPU 0 instructions: (\d+) cycles: (\d+) cumulative IPC: ([\d\.]+)')
L1BTB = re.compile(r'CPU 0 L1BTB Accuracy: ([\d\.]+)% MPKI: ' + NUMBER)
L2BTB = re.compile(r'CPU 0 L2BTB Accuracy:.*?MPKI:\s+' + NUMBER)
L2BTB_WHEN_L1_MISS = re.compile(r'L2 BTB MPKI when L1 missed:\s+' + NUMBER)
BRANCH_CONDITION = re.compile(r'CPU 0 Branch Condition Prediction Accuracy:.*?MPKI:\s+' + NUMBER)


def parse_output_file(file_path):
    """Return the metrics of one .out file, or None if some metric is missing."""
    ipc_data = None
    l1btb_mpki = None
    l1_perfect_prediction = False
    l2btb_mpki = 0.0
    l2btb_mpki_found = False    # from the "L2BTB (when L1 miss)" block
    l2btb_mpki_isolate = 0.0    # from the "L2BTB Accuracy" line, used as fallback
    branch_condition_found = False

    with open(file_path, errors='replace') as f:
        for line in f:
            if ipc_data is None and (m := FINISHED.search(line)):
                ipc_data = (int(m.group(1)), int(m.group(2)), float(m.group(3)))
            elif l1btb_mpki is None and (m := L1BTB.search(line)):
                l1btb_mpki = float(m.group(2))
                # A perfect L1 BTB never looks up the L2 BTB.
                if float(m.group(1)) == 100.0 and l1btb_mpki == 0.0:
                    l1_perfect_prediction = True
                    l2btb_mpki_found = True
            elif 'when L1 miss' in line:
                if l1_perfect_prediction:
                    continue
                if m := L2BTB_WHEN_L1_MISS.search(line):
                    l2btb_mpki = float(m.group(1))
                    l2btb_mpki_found = True
                elif 'Total L2 accesses when L1 missed: 0' in line:
                    l2btb_mpki = 0.0
                    l2btb_mpki_found = True
            elif m := L2BTB.search(line):
                if l1_perfect_prediction:
                    continue
                l2btb_mpki_isolate = float(m.group(1))
                if not l2btb_mpki_found:
                    l2btb_mpki = l2btb_mpki_isolate
            elif BRANCH_CONDITION.search(line):
                branch_condition_found = True

    l2btb_ok = l2btb_mpki_found or l2btb_mpki_isolate > 0
    if not (ipc_data and l1btb_mpki is not None and l2btb_ok and branch_condition_found):
        return None
    instructions, cycles, ipc = ipc_data
    return dict(trace=os.path.basename(file_path), instructions=instructions, cycles=cycles, ipc=ipc,
                l1btb_mpki=l1btb_mpki, l2btb_mpki=l2btb_mpki)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--output-dir', '-o', required=True, help='directory with the ChampSim .out files')
    parser.add_argument('--results-dir', '-r', required=True, help='directory where the CSV is written')
    args = parser.parse_args()

    output_dir = Path(args.output_dir)
    if not output_dir.is_dir():
        raise SystemExit(f"Output directory '{output_dir}' does not exist")
    results_dir = Path(args.results_dir)
    results_dir.mkdir(parents=True, exist_ok=True)
    csv_path = results_dir / f"{output_dir.name.lower().replace('_', '-')}_parse_results.csv"

    rows, failed = [], []
    for root, _dirs, files in os.walk(output_dir):
        config_name = os.path.relpath(root, output_dir)
        for out_file in sorted(f for f in files if f.endswith('.out')):
            file_path = os.path.join(root, out_file)
            parsed = parse_output_file(file_path)
            if parsed:
                rows.append(dict(config_name=config_name, **parsed))
            else:
                failed.append(file_path)

    with open(csv_path, 'w', newline='') as f:
        writer = csv.DictWriter(f, fieldnames=CSV_COLUMNS)
        writer.writeheader()
        writer.writerows(rows)

    print(f"Parsed {len(rows)} files, {len(failed)} failed; CSV written to {csv_path}")
    for path in failed:
        print(f"  incomplete: {path}")


if __name__ == '__main__':
    main()
