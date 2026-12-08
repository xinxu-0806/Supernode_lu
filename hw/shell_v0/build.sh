#!/usr/bin/env bash
# shell_v0 build (no link): software simulation, then tapa analyze + synth + pack (docs/DECISIONS 2026-11-29 item 7 order). Usage: build.sh csim|synth
set -u
cd "$(dirname "$0")"
TOOLS=/data/home/xuxin/block_lu/.tools          # TAPA 0.1.20260825, cbc and the Xilinx 2022.2 shim (read-only use)
TAPA_ROOT=$TOOLS/tapa-0.1.20260825/usr; CBC_ROOT=$TOOLS/cbc-2.10.7/usr; SHIM=$TOOLS/xilinx-2022.2-shim
HLSI=/data/home/xuxin/Xilinx/Vitis_HLS/2022.2/include
export PATH=$HOME/local/zip/usr/bin:$TAPA_ROOT/bin:$CBC_ROOT/bin:$SHIM/bin:$PATH   # zip: docs/TOOLCHAIN_NOTES.md 1
case ${1:-csim} in
  csim)
    g++ -std=c++17 -O1 -g -Wno-attributes -Wno-unknown-pragmas -I$TAPA_ROOT/include -I$HLSI shell.cpp tb_shell.cpp -L$TAPA_ROOT/lib -Wl,-rpath,$TAPA_ROOT/lib \
        -ltapa -lfrt -lglog -lgflags -lthread -lcontext -ldl -lpthread -o csim_shell ;;
  synth)
    mkdir -p build
    export LD_LIBRARY_PATH="$CBC_ROOT/lib/x86_64-linux-gnu:${LD_LIBRARY_PATH:-}"
    export XILINX_HLS="$SHIM" XILINX_VITIS="$SHIM" XILINX_VIVADO="$SHIM"
    cd build && tapa -w tapa_work analyze --top Shell --keep-hierarchy -f ../shell.cpp && \
      tapa -w tapa_work synth --platform xilinx_u280_gen3x16_xdma_1_202211_1 --clock-period 4.0 --jobs 8 --keep-hls-work-dir --enable-synth-util && \
      tapa -w tapa_work pack -o shell_v0.xo ;;
esac
