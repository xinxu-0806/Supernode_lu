#!/usr/bin/env bash
# run_board.sh — raw_bench board run (needs the user's approval; NOT run during the build). Load -> check Mig Calibrated -> quick -> full.
# Stops at the first failure; never resets the board; xbutil only after each host process has exited.
set -u
cd "$(dirname "$0")"; BDF=${BDF:-0000:17:00.1}; X=build/raw_bench.xclbin; OUT=results_$(TZ=Asia/Shanghai date +%Y%m%d_%H%M); mkdir -p $OUT
XB=/opt/xilinx/xrt/bin/xbutil
ATTACH=${ATTACH:-12,13,14,15,16,17,18,19}   # PC of p0..p7 (README.md, from the link's hmss_0 bd)
log() { echo "[$(TZ=Asia/Shanghai date '+%H:%M:%S')] $*" | tee -a $OUT/run.log; }
sha256sum $X raw_bench_host >> $OUT/run.log
step() {
  local name=$1; shift
  log "run $name: raw_bench_host --xclbin $X $*"
  timeout 600 ./raw_bench_host --xclbin $X --attach $ATTACH --out $OUT/raw_$name.csv "$@" > $OUT/host_$name.log 2>&1; local rc=$?
  log "run $name rc=$rc: $(grep -E 'SUMMARY|PASSED|FAILED|WARNING' $OUT/host_$name.log | tr '\n' ' ')"
  $XB examine -d $BDF -r platform > $OUT/platform_after_$name.txt 2>&1
  log "clocks after $name: $(grep -iE 'MHz' $OUT/platform_after_$name.txt | tr -s ' ' | tr '\n' ';')"
  if [ $rc -ne 0 ]; then log "STOP: $name failed (rc=$rc); see $OUT/host_$name.log; no reset"; exit $rc; fi
}
step load --load-only
$XB examine -d $BDF > $OUT/examine_after_load.txt 2>&1
log "after load: $(grep -E 'Mig Calibrated' $OUT/examine_after_load.txt | tr -s ' ') / uuid $(grep -A1 'Xclbin UUID' $OUT/examine_after_load.txt | tail -1 | tr -s ' ')"
if ! grep -qE 'Mig Calibrated +: true' $OUT/examine_after_load.txt; then log "STOP: Mig Calibrated not true after load; no reset"; exit 5; fi
step quick --quick
step full
log "all steps done"
