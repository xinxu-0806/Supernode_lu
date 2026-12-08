#!/usr/bin/env bash
# link.sh local|global : v++ link of hbm_bench.xo at 250 MHz (no board use)
set -u
cd "$(dirname "$0")"; V=$1
PLATFORM=/data/home/xuxin/TCAD_SCALER_latest_bitstream_bundle_20260825/scaler_plus_u280_w16_tail_banked_160_board_20260813/platform/xilinx_u280_gen3x16_xdma_1_202211_1/xilinx_u280_gen3x16_xdma_1_202211_1.xpfm
source /data/home/xuxin/Xilinx/Vitis/2022.2/settings64.sh > /dev/null 2>&1
export PATH=$HOME/local/zip/usr/bin:$PATH   # docs/TOOLCHAIN_NOTES.md 1
mkdir -p build_$V; cd build_$V
/data/home/xuxin/Xilinx/Vitis/2022.2/bin/v++ -l -t hw --platform $PLATFORM --config ../$V.cfg --kernel_frequency 250 -o hbm_bench_$V.xclbin ../hbm_bench.xo --save-temps -j 8 > link.log 2>&1
echo "link $V rc=$?" >> link.log
