#!/bin/bash
# The tables and figures of doc/filtering.md's "Choosing an option", from a clean tree, in one command:
#   tests/cmake/tools/filtering_table/filtering_table.sh <openfx checkout> <output directory> [CMake options...]
# Builds filtering_table (-O3, Ninja) against this SupportExt tree, runs `filtering_table quality` (the sector star,
# and its outputs) and `filtering_table speed 15`, one thread each, and writes <output>/quality.csv, speed.csv,
# tables.md, and fig/*.png (the figures of doc/filtering/). The speed run takes about a minute on an Apple M5 Pro,
# the quality run a few: on a shared machine, run it as one heavy job. Needs CMake, Ninja, a C++17 compiler and
# Python 3 (standard library only).
# The sector star's pixels are the exact means of SupportExt's ofxsSectorStar.h.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
openfx=$(cd "$1" && pwd)
out=$2
shift 2
mkdir -p "$out/fig"
cmake -S "$here" -B "$out/build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DOFX_OPTFLAG=-O3 -DOPENFX_DIR="$openfx" "$@" > "$out/cmake.log"
cmake --build "$out/build" -j"${JOBS:-4}" > "$out/build.log"
OFX_PLUGIN_LOGFILE=/dev/null "$out/build/filtering_table" quality "$out/fig" > "$out/quality.csv"
OFX_PLUGIN_LOGFILE=/dev/null "$out/build/filtering_table" speed 15 > "$out/speed.csv"
python3 -I "$here/filtering_table.py" "$out/speed.csv" "$out/quality.csv" "$out/fig" > "$out/tables.md"
echo "$out/tables.md"
