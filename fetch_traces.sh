#!/usr/bin/env bash
# Download the traces (8.1 GB) into results/traces, next to this script, and check them.
# Needs only curl, tar and md5sum, so it can run on any machine that can write to this
# directory, e.g. your own machine with the cluster directory mounted with sshfs (see README.md).
set -euo pipefail

URL=https://github.com/pAbellan-arch/CoFre/releases/download/traces/CVP_server.tar.part-
here=$(dirname "$(realpath "$0")")
traces=$here/results/traces
mkdir -p "$traces"

echo "Downloading and extracting the traces (8.1 GB) into $traces ..."
for part in 00 01 02 03 04; do
    curl -fsSL "$URL$part"
done | tar -x -C "$traces"

echo "Checking the traces ..."
cd "$traces"
grep -v '^#' "$here/traces.tsv" | awk '{print $2 "  " $1}' | md5sum -c --quiet
echo "Traces OK"
