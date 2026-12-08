#!/usr/bin/env bash
# run_one.sh NAME "CFLAGS" : csynth of array_top.cpp with the given -D flags at 4 ns on the U280 part; prints latency, estimated clock and resources. Work dir: work/NAME.
set -u
cd "$(dirname "$0")"; N=$1; F=$2; export XILINX_HLS=/data/home/xuxin/Xilinx/Vitis_HLS/2022.2; export PATH=$XILINX_HLS/bin:$HOME/local/zip/usr/bin:$PATH
mkdir -p work/$N; cd work/$N; rm -rf prj
cat > run.tcl <<T
open_project -reset prj
set_top ${TOP:-array_top}
add_files ../../${SRC:-array_top.cpp} -cflags "$F"
open_solution -reset sol -flow_target vivado
set_part xcu280-fsvh2892-2L-e
create_clock -period 4 -name default
set_clock_uncertainty 1.08
csynth_design
exit
T
vitis_hls -f run.tcl > run.log 2>&1
R=prj/sol/syn/report/${TOP:-array_top}_csynth.xml
python3 - <<P
import re,sys
try: x=open("$R").read()
except Exception as e: print("$N FAILED (see work/$N/run.log)"); sys.exit(0)
g=lambda t: (re.search("<"+t+">([^<]*)</"+t+">",x) or [None,"?"])[1]
lat=re.search("<Best-caseLatency>([^<]*)",x)
print("$N", "flags=[$F]", "latency",g("Worst-caseLatency"), "interval", g("PipelineInitiationInterval"), "clock_est", g("EstimatedClockPeriod"), "DSP",g("DSP"), "FF",g("FF"), "LUT",g("LUT"))
P
