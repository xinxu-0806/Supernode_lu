#!/usr/bin/env bash
# kernel_sweep.sh NAME "FP flags" ... : tapa synth (HLS only, no utilisation run) of m0.cpp in build_fp/NAME with the given operator bindings (m0.cpp: FP_ADD_IMPL / FP_ADD_LAT /
# FP_MUL_IMPL / FP_MUL_LAT); prints collect.py's line (L_exec, EXEC depth, timing). Several configurations in parallel: kernel_sweep.sh "n1" "flags1" "n2" "flags2" ...
set -u
cd "$(dirname "$0")/.."
run() { n=$1; f=$2; rm -rf build_fp/$n; mkdir -p build_fp
  ( SYNTH_UTIL= FP_CFLAGS="$f" BUILD=build_fp/$n ./build.sh synth > build_fp/$n.log 2>&1; ./fp_sweep/collect.py build_fp/$n > build_fp/$n.result 2>&1 ); }
while [ $# -ge 2 ]; do run "$1" "$2" & shift 2; done; wait
