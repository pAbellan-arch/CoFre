#!/usr/bin/env bash
# Run the artifact on a SLURM cluster with Apptainer.
#
# Usage: ./run_slurm.sh {basic | extended | full} [SBATCH_OPTION ...]
#   e.g. MAX_PARALLEL=300 ./run_slurm.sh full
#   SIF=path        container image or sandbox directory (default: CoFre-HPCA27-apptainer.sif)
#   TRACES_DIR=path use traces in another directory instead of results/traces
#   JOBS=N          simulations run in parallel by each array task (default 1)
#   MAX_PARALLEL=N  run at most N array tasks at the same time (default: no limit)
#
# The traces must already be in results/traces: download them before, outside
# the cluster (see the SLURM section of README.md). This script only submits
# three chained jobs (the results directory must be on storage shared with the
# compute nodes):
# 1. build: builds the binaries.
# 2. simulate: a job array with one task per trace; each task runs every
#    binary of the mode on its trace. Starts when the build job succeeds.
# 3. report: parses the outputs and plots the figures once every task has
#    finished successfully. It requests 4 GB: the file cache counts towards the
#    job memory, although Python itself needs ~200 MB.
# If some jobs fail, run the same command again: finished simulations are skipped.
set -euo pipefail

mode=$1
shift
sif=$(realpath "${SIF:-CoFre-HPCA27-apptainer.sif}")
results="$PWD/results"
jobs=${JOBS:-1}
num_traces=785  # lines of traces.tsv
mkdir -p "$results/slurm"

run="apptainer run --bind $results:/results"
traces_option=""
if [[ -n ${TRACES_DIR:-} ]]; then
    run="$run --bind $(realpath "$TRACES_DIR"):/traces"
    traces_option="--traces-dir /traces"
fi
run="$run $sif $mode"

# Submitting without the traces would only make every simulation task fail.
if [[ -z $traces_option ]]; then
    missing=0
    for trace in $(grep -v '^#' "$(dirname "$(realpath "$0")")/traces.tsv" | cut -f1); do
        [[ -e $results/traces/$trace ]] || missing=$((missing + 1))
    done
    if (( missing > 0 )); then
        echo "$missing of $num_traces traces are missing in $results/traces." >&2
        echo "Download them first with fetch_traces.sh (see the SLURM section of README.md)." >&2
        exit 1
    fi
fi
build_command="$run --step build"

build=$(sbatch --parsable --cpus-per-task=8 --job-name="cofre-$mode-build" \
    --output="$results/slurm/build_%j.log" "$@" --wrap="$build_command")
array=$(sbatch --parsable --dependency=afterok:"$build" \
    --array=0-$((num_traces - 1))${MAX_PARALLEL:+%$MAX_PARALLEL} \
    --nodes=1 --ntasks=1 --cpus-per-task="$jobs" --job-name="cofre-$mode" --output="$results/slurm/%A_%a.log" "$@" \
    --wrap="$run --step simulate --jobs $jobs $traces_option --trace-index \$SLURM_ARRAY_TASK_ID")
report=$(sbatch --parsable --dependency=afterok:"$array" --mem=4G --job-name="cofre-$mode-report" \
    --output="$results/slurm/report_%j.log" "$@" --wrap="$run --step report")
echo "Submitted build (job $build), simulations (job $array) and report (job $report)."
echo "Figures will be written to $results/figures"
