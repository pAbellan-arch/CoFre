#!/usr/bin/env bash
# Reproduce the figures of the CoFre paper with one command.
#
# Usage: ./run.sh {basic | extended | full} [local | slurm] [NAME=VALUE ...] [OPTION ...]
#   local (default): run everything on this machine, JOBS simulations in parallel
#                    (default: all cores). OPTIONs go to run_artifact.py, e.g. --step report.
#   slurm:           submit the build, simulation and report jobs to a SLURM cluster (traces downloaded before)
#                    (needs Apptainer). OPTIONs go to sbatch, if the cluster needs any.
# Settings (NAME=VALUE, also accepted as environment variables; see README.md):
#   ENGINE={apptainer | docker}  container engine (default: Apptainer if installed, else Docker)
#   DOCKER_BASE={ubuntu | debian} base of the Docker image (default: ubuntu); implies ENGINE=docker
#   JOBS=N, TRACES_DIR=path, SIF=path, MAX_PARALLEL=N
# Results and figures are written to ./results.
set -euo pipefail

SIF_URL="https://github.com/pAbellan-arch/CoFre/releases/download/image/CoFre-HPCA27-apptainer.sif"
here=$(dirname "$(realpath "$0")")

if [[ $# -lt 1 ]]; then
    echo "Usage: ./run.sh {basic | extended | full} [local | slurm] [NAME=VALUE ...] [OPTION ...]; see README.md" >&2
    exit 1
fi
mode=$1
shift
where=local
if [[ ${1:-} == local || ${1:-} == slurm ]]; then
    where=$1
    shift
fi
# Settings given as NAME=VALUE arguments; the scripts called below read them from the environment.
while [[ ${1:-} == [A-Za-z]*=* ]]; do
    case ${1%%=*} in
        ENGINE | DOCKER_BASE | JOBS | TRACES_DIR | SIF | MAX_PARALLEL) export "$1" ;;
        *) echo "Unknown setting ${1%%=*}; see README.md" >&2; exit 1 ;;
    esac
    shift
done

engine=${ENGINE:-}
if [[ -z $engine && -n ${DOCKER_BASE:-} ]]; then
    engine=docker
fi
if [[ -z $engine ]]; then
    if command -v apptainer >/dev/null; then
        engine=apptainer
    elif command -v docker >/dev/null; then
        engine=docker
    else
        echo "Neither Apptainer nor Docker is installed. Install one of them and run ./run.sh again;" >&2
        echo "see the Requirements section of README.md." >&2
        exit 1
    fi
fi
if [[ -n ${DOCKER_BASE:-} && $engine != docker ]]; then
    echo "DOCKER_BASE needs ENGINE=docker" >&2
    exit 1
fi
if [[ $where == slurm && $engine != apptainer ]]; then
    echo "Running on SLURM needs Apptainer; see README.md" >&2
    exit 1
fi

if [[ $engine == apptainer ]]; then
    export SIF=${SIF:-$PWD/CoFre-HPCA27-apptainer.sif}
    if [[ ! -e $SIF ]]; then
        echo "Downloading the Apptainer image to $SIF ..."
        curl -fL --retry 3 -o "$SIF.part" "$SIF_URL"
        mv "$SIF.part" "$SIF"
    fi
    # Without squashfuse, every SLURM task would unpack the image again: unpack it once to a directory.
    if [[ $where == slurm && $SIF == "$PWD/CoFre-HPCA27-apptainer.sif" ]]; then
        if [[ ! -d $PWD/cofre_sandbox ]]; then
            echo "Unpacking the Apptainer image to $PWD/cofre_sandbox ..."
            rm -rf "$PWD/cofre_sandbox.part"
            apptainer build --sandbox "$PWD/cofre_sandbox.part" "$SIF"
            mv "$PWD/cofre_sandbox.part" "$PWD/cofre_sandbox"
        fi
        export SIF=$PWD/cofre_sandbox
    fi
else
    case ${DOCKER_BASE:-ubuntu} in
        ubuntu) base=ubuntu:24.04 image=cofre-artifact ;;
        debian) base=docker.io/library/debian:trixie-slim image=cofre-artifact:debian ;;
        *) echo "DOCKER_BASE must be ubuntu or debian" >&2; exit 1 ;;
    esac
    export DOCKER_IMAGE=$image
    if ! docker image inspect "$image" >/dev/null 2>&1; then
        echo "Building the Docker image $image on $base ..."
        docker build --build-arg BASE="$base" -t "$image" "$here"
    fi
fi

if [[ $where == local ]]; then
    exec "$here/run_local.sh" "$mode" "${JOBS:-$(nproc)}" "$engine" "$@"
else
    exec "$here/run_slurm.sh" "$mode" "$@"
fi
