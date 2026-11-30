#!/usr/bin/env bash
# Run the artifact on this machine.
#
# Usage: ./run_local.sh {basic | extended | full} JOBS [docker | apptainer] [RUN_ARTIFACT_OPTION ...]
#   JOBS: simulations run in parallel (one core each).
#   The container engine defaults to Apptainer (CoFre-HPCA27-apptainer.sif) if installed, otherwise Docker.
#   TRACES_DIR=/path/to/traces uses traces already on disk instead of downloading them.
# Results and figures are written to ./results. If the run is interrupted,
# run the same command again: finished simulations are skipped.
set -euo pipefail

mode=$1
jobs=$2
shift 2
engine=$(command -v apptainer >/dev/null && echo apptainer || echo docker)
if [[ ${1:-} == docker || ${1:-} == apptainer ]]; then
    engine=$1
    shift
fi

results="$PWD/results"
mkdir -p "$results"
mounts=("$results:/results")
args=("$mode" --jobs "$jobs")
if [[ -n ${TRACES_DIR:-} ]]; then
    mounts+=("$(realpath "$TRACES_DIR"):/traces")
    args+=(--traces-dir /traces)
fi

if [[ $engine == apptainer ]]; then
    binds=()
    for mount in "${mounts[@]}"; do binds+=(--bind "$mount"); done
    apptainer run "${binds[@]}" "${SIF:-CoFre-HPCA27-apptainer.sif}" "${args[@]}" "$@"
else
    volumes=()
    for mount in "${mounts[@]}"; do volumes+=(-v "$mount"); done
    # label=disable: let the container read the mounted folders on SELinux hosts without relabeling them.
    docker run --rm --user "$(id -u):$(id -g)" --security-opt label=disable "${volumes[@]}" \
        "${DOCKER_IMAGE:-cofre-artifact}" "${args[@]}" "$@"
fi
