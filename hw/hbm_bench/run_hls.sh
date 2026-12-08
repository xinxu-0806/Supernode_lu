#!/usr/bin/env bash
# csim + csynth + export (hls_prj) and cosim of the small configuration (cosim_prj); zip on PATH (docs/TOOLCHAIN_NOTES.md 1)
cd "$(dirname "$0")"; export PATH=$HOME/local/zip/usr/bin:$PATH
/data/home/xuxin/Xilinx/Vitis_HLS/2022.2/bin/vitis_hls -f run_hls.tcl > hls.log 2>&1; echo "hls rc=$?" >> hls.log
grep -E "CSIM|TB PASSED|COSIM 212-(316|1000|4)" hls.log | grep -v Bitsize
