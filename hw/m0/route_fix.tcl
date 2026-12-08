# post-route phys_opt hook (link 3, 2026-12-04: phys_opt reached WNS +0.001 ns but left one net unrouted -> DRC RTSTAT-1, no bitstream):
# route whatever is unrouted or conflicting, then write the evidence: route status (unrouted nets must be 0), DRC, timing summary (files in impl_1)
set un [get_nets -hierarchical -quiet -filter {ROUTE_STATUS == UNROUTED || ROUTE_STATUS == CONFLICTS}]
puts "route_fix: [llength $un] unrouted / conflicting nets after post-route phys_opt"
if {[llength $un] > 0} { route_design -nets $un }
report_route_status -file route_fix_route_status.rpt
report_drc -file route_fix_drc.rpt
report_timing_summary -max_paths 10 -file route_fix_timing.rpt
