#!/usr/bin/env bash
# link.sh [MHz]: v++ link of raw_bench.xo (default 250 MHz) into build/raw_bench.xclbin (no board use). Same flow as hw/hbm_bench/link.sh.
set -u
cd "$(dirname "$0")"; F=${1:-250}
PLATFORM=/data/home/xuxin/TCAD_SCALER_latest_bitstream_bundle_20260825/scaler_plus_u280_w16_tail_banked_160_board_20260813/platform/xilinx_u280_gen3x16_xdma_1_202211_1/xilinx_u280_gen3x16_xdma_1_202211_1.xpfm
source /data/home/xuxin/Xilinx/Vitis/2022.2/settings64.sh > /dev/null 2>&1
export PATH=$HOME/local/zip/usr/bin:$PATH   # docs/TOOLCHAIN_NOTES.md 1
mkdir -p build; cd build
timeout 14400 /data/home/xuxin/Xilinx/Vitis/2022.2/bin/v++ -l -t hw --platform $PLATFORM --config ../raw_bench.cfg --kernel_frequency $F -o raw_bench.xclbin ../raw_bench.xo --save-temps -j 8 > link.log 2>&1
echo "link rc=$?" >> link.log
