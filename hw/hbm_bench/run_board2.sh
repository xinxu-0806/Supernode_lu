#!/usr/bin/env bash
# run_board2.sh (2026-11-30, second window): check point on the global xclbin, then near, far, then the rest of the local run.
# Write points with burst beats x outstanding >= 1024 are skipped by the host. Stops at the first failure; never resets the board; xbutil only after each host process exited.
set -u
cd "$(dirname "$0")"; BDF=0000:17:00.1; OUT=results_$(TZ=Asia/Shanghai date +%Y%m%d_%H%M); mkdir -p $OUT
XB=/opt/xilinx/xrt/bin/xbutil
log() { echo "[$(TZ=Asia/Shanghai date '+%H:%M:%S')] $*" | tee -a $OUT/run.log; }
sha256sum build_local/hbm_bench_local.xclbin build_global/hbm_bench_global.xclbin hbm_bench_host >> $OUT/run.log
step() {
  local name=$1 x=$2; shift 2
  log "pre-check $name: $($XB examine -d $BDF -r dynamic-regions 2>&1 | grep -E 'Xclbin UUID' -A1 | tail -1 | tr -s ' ') / $($XB examine -d $BDF -r dynamic-regions 2>&1 | grep -E '^ +0 ' | tr -s ' ')"
  log "run $name: hbm_bench_host --xclbin $x $*"
  timeout 1800 ./hbm_bench_host --xclbin $x --out $OUT/results_$name.csv "$@" > $OUT/host_$name.log 2>&1; local rc=$?
  log "run $name rc=$rc"
  $XB examine -d $BDF -r platform > $OUT/platform_after_$name.txt 2>&1
  $XB examine -d $BDF -r dynamic-regions > $OUT/dynamic_after_$name.txt 2>&1
  log "clocks after $name: $(grep -iE 'MHz' $OUT/platform_after_$name.txt | tr -s ' ' | tr '\n' ';')"
  if [ $rc -ne 0 ]; then log "STOP: $name failed (rc=$rc); see $OUT/host_$name.log; no reset"; exit $rc; fi
}
step load build_global/hbm_bench_global.xclbin --load-only
$XB examine -d $BDF > $OUT/examine_after_load.txt 2>&1
log "after load: $(grep -E 'Mig Calibrated' $OUT/examine_after_load.txt | tr -s ' ') / uuid $(grep -A1 'Xclbin UUID' $OUT/examine_after_load.txt | tail -1 | tr -s ' ')"
if ! grep -qE 'Mig Calibrated +: true' $OUT/examine_after_load.txt; then log "STOP: Mig Calibrated not true after load; no reset"; exit 5; fi
step check build_global/hbm_bench_global.xclbin --placement near --check
step near build_global/hbm_bench_global.xclbin --placement near --bo-test
step far build_global/hbm_bench_global.xclbin --placement far
step local_rest build_local/hbm_bench_local.xclbin --placement local --writes-only --min-burst-bytes 4096
log "all steps done"
