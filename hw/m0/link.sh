#!/usr/bin/env bash
# link.sh: M0 step 4 (TASK_M0 6): tapa synth (with per-task utilisation) -> floorplan (m0_link.cfg) -> pack -> quick cosim of the floorplanned .xo (ex7x7, add20
# blocked level) -> memory check (available - 60 GB >= 25 GB, no other link) -> v++ link at 250 MHz. No board use. Output in build_link/, log link_<time>.log.
# SKIP_SYNTH=1 reuses build_link/tapa_work. STAGE=prep stops before the link; STAGE=link skips everything before it (reuses build_link/m0_fp.xo).
set -u
cd "$(dirname "$0")"; B=${B:-build_link}; T=$(TZ=Asia/Shanghai date +%Y%m%d_%H%M); P=${PLANS:-/data/home/xuxin/supernode_lu/m0_plans}
TOOLS=/data/home/xuxin/block_lu/.tools; TAPA_ROOT=$TOOLS/tapa-0.1.20260825/usr; CBC_ROOT=$TOOLS/cbc-2.10.7/usr; SHIM=$TOOLS/xilinx-2022.2-shim
say() { echo "[$(TZ=Asia/Shanghai date +%H:%M)] $*"; }
if [ "${STAGE:-all}" != link ]; then
  if [ "${SKIP_SYNTH:-0}" != 1 ]; then
    cp build.sh build_run_link.sh; BUILD=$B ./build_run_link.sh synth > $B.synth.log 2>&1; rc=$?; rm -f build_run_link.sh
    [ $rc = 0 ] || { say "synth failed rc=$rc"; exit 1; }; say "synth ok"
  fi
  ( export PATH=$HOME/local/zip/usr/bin:$TAPA_ROOT/bin:$CBC_ROOT/bin:$SHIM/bin:$PATH LD_LIBRARY_PATH=$CBC_ROOT/lib/x86_64-linux-gnu:${LD_LIBRARY_PATH:-}
    export XILINX_HLS=$SHIM XILINX_VITIS=$SHIM XILINX_VIVADO=$SHIM
    cd $B && tapa -w tapa_work floorplan --connectivity ../m0_floorplan.cfg --usage-limit 0.70 --partition-strategy auto --pp-scheme double > ../$B.floorplan.log 2>&1 && \
    tapa -w tapa_work pack -o m0_fp.xo --connectivity ../m0_floorplan.cfg > ../$B.pack.log 2>&1 ) || { say "floorplan / pack failed"; exit 1; }
  say "floorplan + pack ok: $B/m0_fp.xo"
  export FRT_COSIM_TIMEOUT_SECONDS=14400
  XO=$B/m0_fp.xo ./build.sh cosim $P/ex/ex7x7 > cosim_fp_ex7x7_$T.log 2>&1 & XO=$B/m0_fp.xo ./build.sh cosim $P/l4_add20_lvl --perf > cosim_fp_add20_lvl_$T.log 2>&1 & wait
  for c in ex7x7 add20_lvl; do r=$(grep -oE "M0 CSIM (PASSED|FAILED)" cosim_fp_${c}_$T.log | tail -1); say "cosim $c: ${r:-no result}"; [ "$r" = "M0 CSIM PASSED" ] || exit 1; done
fi
[ "${STAGE:-all}" = prep ] && { say "prep done (STAGE=prep): check $B/tapa_work/floorplan-connectivity.ini, then STAGE=link"; exit 0; }
avail=$(free -g | awk 'NR==2{print $7}'); others=$(pgrep -c -x vivado); say "memory available $avail GB, other vivado processes $others"
[ $((avail - 60)) -ge 25 ] || { say "not enough memory for link (need available - 60 >= 25 GB)"; exit 1; }
PLATFORM=/data/home/xuxin/TCAD_SCALER_latest_bitstream_bundle_20260825/scaler_plus_u280_w16_tail_banked_160_board_20260813/platform/xilinx_u280_gen3x16_xdma_1_202211_1/xilinx_u280_gen3x16_xdma_1_202211_1.xpfm
source /data/home/xuxin/Xilinx/Vitis/2022.2/settings64.sh > /dev/null 2>&1; export PATH=$HOME/local/zip/usr/bin:$PATH
FREQ=${FREQ:-250}   # MHz. m0_link.cfg puts M0 on a fixed (unscalable) clock: v++ does not lower it on a timing miss, it refuses the bitstream (link6), so a lower frequency is a new link
sed "s/^freqHz=[0-9]*:M0/freqHz=${FREQ}000000:M0/" m0_link.cfg > $B/m0_link_${FREQ}.cfg
W=$(pwd)/$B/tapa_work; FPCFG=$(pwd)/$B/m0_link_${FREQ}.cfg; XDC=$W/floorplan.xdc   # floorplan-connectivity.ini only repeats m0_floorplan.cfg (single channels); the link needs the ranges
cd $B && /data/home/xuxin/Xilinx/Vitis/2022.2/bin/v++ -l -t hw --platform $PLATFORM --config $FPCFG --connectivity.nk M0:1:M0 --kernel_frequency $FREQ \
  --vivado.synth.jobs 8 --vivado.prop=run.impl_1.STEPS.OPT_DESIGN.TCL.PRE=$XDC --vivado.prop=run.impl_1.STEPS.PHYS_OPT_DESIGN.IS_ENABLED=1 --vivado.prop=run.impl_1.STEPS.POST_ROUTE_PHYS_OPT_DESIGN.IS_ENABLED=1 --vivado.prop=run.impl_1.STEPS.POST_ROUTE_PHYS_OPT_DESIGN.TCL.POST=$(pwd)/../route_fix.tcl \
  --vivado.prop "run.impl_1.{STEPS.OPT_DESIGN.ARGS.MORE OPTIONS}={-retarget -propconst -sweep -bram_power_opt -shift_register_opt}" \
  --save-temps --temp_dir link_tmp --report_level 2 -o m0.xclbin m0_fp.xo > link.log 2>&1
rc=$?; say "v++ link rc=$rc (build_link/link.log)"; exit $rc
