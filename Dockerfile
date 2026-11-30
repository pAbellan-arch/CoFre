# CoFre artifact image.
#   docker build -t cofre-artifact .
#   docker save -o CoFre-HPCA27-docker.tar cofre-artifact
#   apptainer build CoFre-HPCA27-apptainer.sif docker-archive://CoFre-HPCA27-docker.tar
# The published images use Ubuntu; --build-arg BASE=docker.io/library/debian:trixie-slim builds a Debian one.
ARG BASE=ubuntu:24.04
FROM ${BASE}

RUN apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
        g++ make python3 python3-venv xz-utils ca-certificates \
        texlive-extra-utils texlive-latex-base ghostscript \
    && rm -rf /var/lib/apt/lists/*

# Plotting libraries pinned to the versions used to produce the paper figures.
RUN python3 -m venv /opt/venv \
    && /opt/venv/bin/pip install --no-cache-dir matplotlib==3.11.2 numpy==2.5.3 pandas==3.0.6

ENV PATH=/opt/venv/bin:$PATH \
    PYTHONDONTWRITEBYTECODE=1 \
    MPLCONFIGDIR=/tmp/matplotlib

COPY . /opt/cofre
ENTRYPOINT ["python3", "/opt/cofre/run_artifact.py"]
