// Public interface of fpga_plan_stats.cpp (supernode_lu project, not part of HiSLU).
#pragma once
#include "analysis/supernode/plan.h"
#include "ordering/nested_dissection_ordering.h"
#include <string>
#include <vector>

// Optional facts the SupernodePlan does not carry; the driver fills what it knows.
struct FpgaStatsMeta {
    std::string matrix = "-";     // name for summary_row.csv
    std::string ordering = "-";   // e.g. "hislu-nd" or "amd"
    std::string note = "-";       // e.g. "values=pattern(1.0)"
    int width = 0;                // max supernode width W passed to make_supernode_plan
    long long nnz_A = -1;         // nnz of the input matrix (after symmetric expansion); -1 = unknown
    long long nnz_LU = -1;        // unpadded nnz(L+U) of the filled pattern (diagonal once); -1 = unknown
};

void hislu_fpga_stats(const SupernodePlan&, const std::vector<int>& node_to_region,
                      const std::vector<Region>& regions, const char* out_dir,
                      const FpgaStatsMeta& meta);
// Same, with default (unknown) meta.
void hislu_fpga_stats(const SupernodePlan&, const std::vector<int>& node_to_region,
                      const std::vector<Region>& regions, const char* out_dir);
