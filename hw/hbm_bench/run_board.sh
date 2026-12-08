#!/usr/bin/env bash
# run_board.sh: the three approved runs of MEASUREMENT_PLAN.md (v2 xclbins). Stops at the first failure; never resets the board.
# The host process (which holds the BOs) does not fork; xbutil is called by this script after each host process has exited.
set -u
cd "$(dirname "$0")"; BDF=0000:17:00.1; OUT=results_$(TZ=Asia/Shanghai date +%Y%m%d_%H%M); mkdir -p $OUT
XB=/opt/xilinx/xrt/bin/xbutil
log() { echo "[$(TZ=Asia/Shanghai date '+%H:%M:%S')] $*" | tee -a $OUT/run.log; }
sha256sum build_local/hbm_bench_local.xclbin build_global/hbm_bench_global.xclbin hbm_bench_host >> $OUT/run.log
step() {   # step NAME XCLBIN ARGS...
  local name=$1 x=$2; shift 2
  log "pre-check $name: $($XB examine -d $BDF -r dynamic-regions 2>&1 | grep -E 'Status|IDLE|RUNNING|Xclbin UUID' -A1 | tr -s ' ' | tr '\n' ' ' | cut -c1-200)"
  log "run $name: hbm_bench_host --xclbin $x $*"
  timeout 1800 ./hbm_bench_host --xclbin $x --out $OUT/results_$name.csv "$@" > $OUT/host_$name.log 2>&1; local rc=$?
  log "run $name rc=$rc"
  $XB examine -d $BDF -r platform > $OUT/platform_after_$name.txt 2>&1
  $XB examine -d $BDF -r dynamic-regions > $OUT/dynamic_after_$name.txt 2>&1
  log "clocks after $name: $(grep -iE 'clock|MHz' $OUT/platform_after_$name.txt | tr -s ' ' | tr '\n' ';' | cut -c1-300)"
  if [ $rc -ne 0 ]; then log "STOP: $name failed (rc=$rc); see $OUT/host_$name.log; no reset"; exit $rc; fi
}
step local build_local/hbm_bench_local.xclbin --placement local
step near build_global/hbm_bench_global.xclbin --placement near --bo-test
step far build_global/hbm_bench_global.xclbin --placement far
log "all three runs done"
