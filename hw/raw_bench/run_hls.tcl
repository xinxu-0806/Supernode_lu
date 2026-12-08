# 1) hls_prj: csim (full test bench) -> csynth -> export raw_bench.xo   2) cosim_prj: C/RTL co-simulation, small test bench
open_project -reset hls_prj
set_top raw_bench
add_files raw_bench.cpp
add_files -tb tb_raw_bench.cpp
open_solution -reset sol -flow_target vitis
set_part xcu280-fsvh2892-2L-e
create_clock -period 3.333
csim_design
csynth_design
export_design -format xo -output raw_bench.xo
close_project
open_project -reset cosim_prj
set_top raw_bench
add_files raw_bench.cpp
add_files -tb tb_cosim.cpp -cflags "-I/data/home/xuxin/supernode_lu/supernode_lu_kickoff/hw/raw_bench"
open_solution -reset sol -flow_target vitis
set_part xcu280-fsvh2892-2L-e
create_clock -period 3.333
csynth_design
cosim_design -trace_level none
exit
