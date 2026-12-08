#!/usr/bin/env bash
# m0 build (no link): software simulation, then tapa analyze + synth + pack (docs/DECISIONS 2026-11-29 item 7 order). Usage: build.sh csim|csim-mutant NAME|synth|cosim DIR [tb options]|host
# SYNTH_UTIL= (empty) skips the per-task Vivado utilisation run (HLS estimates only; about 30 min faster)
set -u
cd "$(dirname "$0")"
TOOLS=/data/home/xuxin/block_lu/.tools          # TAPA 0.1.20260825, cbc and the Xilinx 2022.2 shim (read-only use)
TAPA_ROOT=$TOOLS/tapa-0.1.20260825/usr; CBC_ROOT=$TOOLS/cbc-2.10.7/usr; SHIM=$TOOLS/xilinx-2022.2-shim
HLSI=/data/home/xuxin/Xilinx/Vitis_HLS/2022.2/include
export PATH=$HOME/local/zip/usr/bin:$TAPA_ROOT/bin:$CBC_ROOT/bin:$SHIM/bin:$PATH   # zip: docs/TOOLCHAIN_NOTES.md 1
case ${1:-csim} in
  csim)   # CSIM_FLAGS: extra -D flags (e.g. -DM0_HB_SHIFT=8 for the heartbeat test)
    g++ -std=c++17 -O1 -g -Wno-attributes -Wno-unknown-pragmas ${CSIM_FLAGS:-} -I$TAPA_ROOT/include -I$HLSI m0.cpp tb_m0.cpp ../../tools/golden/golden.cpp ../../tools/planner/static_check.cpp -I../../tools/golden -I../../tools/planner -mavx512f -mavx512dq -ffp-contract=off -mno-fma -L$TAPA_ROOT/lib -Wl,-rpath,$TAPA_ROOT/lib \
        -ltapa -lfrt -lglog -lgflags -lthread -lcontext -ldl -lpthread -o ${CSIM_OUT:-csim_m0} ;;
  csim-mutant)   # mutation tests of the stall switch: build.sh csim-mutant CP_TOTAL -> csim_m0_mut with -DM0_MUTANT_CP_TOTAL
    g++ -std=c++17 -O1 -g -Wno-attributes -Wno-unknown-pragmas -DM0_MUTANT_$2 -I$TAPA_ROOT/include -I$HLSI m0.cpp tb_m0.cpp ../../tools/golden/golden.cpp ../../tools/planner/static_check.cpp -I../../tools/golden -I../../tools/planner -mavx512f -mavx512dq -ffp-contract=off -mno-fma -L$TAPA_ROOT/lib -Wl,-rpath,$TAPA_ROOT/lib \
        -ltapa -lfrt -lglog -lgflags -lthread -lcontext -ldl -lpthread -o csim_m0_mut ;;
  synth)
    BUILD=${BUILD:-build}; mkdir -p $BUILD   # BUILD: work directory (parallel runs of the floating-point sweep); FP_CFLAGS: -D flags for the operator bindings (m0.cpp)
    export LD_LIBRARY_PATH="$CBC_ROOT/lib/x86_64-linux-gnu:${LD_LIBRARY_PATH:-}"
    export XILINX_HLS="$SHIM" XILINX_VITIS="$SHIM" XILINX_VIVADO="$SHIM"
    M0CPP=$(pwd)/m0.cpp; FC=$(pwd)/fifo_count.py; cd $BUILD && tapa -w tapa_work analyze --top M0 --keep-hierarchy -f $M0CPP $(for f in ${FP_CFLAGS:-}; do printf -- '--cflags=%s ' $f; done) && \
      tapa -w tapa_work synth --platform xilinx_u280_gen3x16_xdma_1_202211_1 --clock-period 4.0 --jobs 8 --keep-hls-work-dir ${SYNTH_UTIL---enable-synth-util} && \
      tapa -w tapa_work pack -o m0.xo && python3 -I $FC tapa_work/tapa.json --classify > fifo_count.txt && head -1 fifo_count.txt ;;   # FIFO instances (TAPA graph) in the build record
  host)   # board host (XRT native API; one BO on fact_rd and fact_wr)
    g++ -std=c++17 -O2 host_m0.cpp ../../tools/golden/golden.cpp -I../../tools/golden -I../../tools/planner -I/opt/xilinx/xrt/include -mavx512f -mavx512dq -ffp-contract=off -mno-fma \
        -L/opt/xilinx/xrt/lib -Wl,-rpath,/opt/xilinx/xrt/lib -lxrt_coreutil -lpthread -o host_m0 ;;
  cosim)
    shift; export XILINX_VIVADO=/data/home/xuxin/Xilinx/Vivado/2022.2   # settings64.sh points at the old /data1 install path (docs/TOOLCHAIN_NOTES.md 10)
    export PATH=$HOME/local/zip/usr/bin:$XILINX_VIVADO/bin:/usr/local/bin:/usr/bin:/bin   # no shim on PATH: frt runs the real vivado/xsim
    export FRT_XSIM_PART_NUM=xcu280-fsvh2892-2L-e   # frt default part (xc7a100t) is not installed
    ./csim_m0 "$@" --bitstream ${XO:-build/m0.xo} ;;   # XO: another kernel, e.g. build_d1/m0.xo
esac
