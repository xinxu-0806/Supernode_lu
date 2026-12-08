# 1) hls_prj: csim with the full test bench -> csynth -> export .xo   2) cosim_prj: the same kernel, C/RTL co-simulation of the small configuration
open_project -reset hls_prj
set_top hbm_bench
add_files hbm_bench.cpp
add_files -tb tb_hbm_bench.cpp
open_solution -reset sol -flow_target vitis
set_part xcu280-fsvh2892-2L-e
create_clock -period 4.0
csim_design
csynth_design
export_design -format xo -output hbm_bench.xo
close_project
open_project -reset cosim_prj
set_top hbm_bench
add_files hbm_bench.cpp
add_files -tb tb_cosim.cpp -cflags "-I/data/home/xuxin/supernode_lu/supernode_lu_kickoff/hw/hbm_bench"
open_solution -reset sol -flow_target vitis
set_part xcu280-fsvh2892-2L-e
create_clock -period 4.0
csynth_design
cosim_design -trace_level none
exit
