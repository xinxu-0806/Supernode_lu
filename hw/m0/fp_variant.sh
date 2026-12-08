#!/usr/bin/env bash
# fp_variant.sh B "FLAGS": synth (FP_CFLAGS=FLAGS) -> floorplan -> pack into $B/m0_fp.xo (the steps of link.sh before the link), then cosim of ex7x7 and of $PLAN
# (floorplanned netlist). Credit experiment 2026-12-06. Output: $B.{synth,floorplan,pack}.log, cosim_fp_<B>_{ex7x7,plan}.log, $B.done
set -u
cd "$(dirname "$0")"; B=$1; FLAGS=${2:-}; PLAN=${PLAN:-/data/home/xuxin/supernode_lu/m0_plans/board_sherman3_ls}; P=/data/home/xuxin/supernode_lu/m0_plans
TOOLS=/data/home/xuxin/block_lu/.tools; TAPA_ROOT=$TOOLS/tapa-0.1.20260825/usr; CBC_ROOT=$TOOLS/cbc-2.10.7/usr; SHIM=$TOOLS/xilinx-2022.2-shim
say() { echo "[$(TZ=Asia/Shanghai date +%H:%M)] $*" | tee -a $B.done; }
FP_CFLAGS="$FLAGS" BUILD=$B ./build.sh synth > $B.synth.log 2>&1 || { say "synth failed"; exit 1; }; say "synth ok ($FLAGS)"
( export PATH=$HOME/local/zip/usr/bin:$TAPA_ROOT/bin:$CBC_ROOT/bin:$SHIM/bin:$PATH LD_LIBRARY_PATH=$CBC_ROOT/lib/x86_64-linux-gnu:${LD_LIBRARY_PATH:-}
  export XILINX_HLS=$SHIM XILINX_VITIS=$SHIM XILINX_VIVADO=$SHIM
  cd $B && tapa -w tapa_work floorplan --connectivity ../m0_floorplan.cfg --usage-limit 0.70 --partition-strategy auto --pp-scheme double > ../$B.floorplan.log 2>&1 && \
  tapa -w tapa_work pack -o m0_fp.xo --connectivity ../m0_floorplan.cfg > ../$B.pack.log 2>&1 ) || { say "floorplan / pack failed"; exit 1; }
say "floorplan + pack ok"
XO=$B/m0_fp.xo timeout 1800 ./build.sh cosim $P/ex/ex7x7 > cosim_fp_${B}_ex7x7.log 2>&1; say "cosim ex7x7: $(grep -oE 'M0 CSIM (PASSED|FAILED)' cosim_fp_${B}_ex7x7.log | tail -1)"
grep -q "M0 CSIM PASSED" cosim_fp_${B}_ex7x7.log || exit 1
XO=$B/m0_fp.xo timeout ${PLAN_TIMEOUT:-43200} ./build.sh cosim $PLAN --perf > cosim_fp_${B}_plan.log 2>&1; say "cosim $(basename $PLAN): rc=$? $(grep -oE 'M0 CSIM (PASSED|FAILED)|total_cycles=[0-9]+' cosim_fp_${B}_plan.log | tr '\n' ' ')"
