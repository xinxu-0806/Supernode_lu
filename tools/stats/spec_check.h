// spec_check — checks the structural assumptions of SPEC_v0 section 4.2 / 5.3 on a HiSLU supernode plan, and measures the
// quantities the M-1 step 1 report needs (supernode_lu project; statistics/checker only, not the planner).
//
// For every APPLY(s -> o) pair (same owner definition as row_compressed_stats) it derives the SPEC sub-head fields from the
// sorted lists R_s (rows below the diagonal block) and C_s (columns right of it):
//   vertical arm exists iff block U(s,o) exists:
//     vmask   = bit j set iff column ptr[o]+j is in C_s                       (16 bits, w_o <= 16)
//     vres0   = index in C_s of the first column >= ptr[o]                    (resident start)
//     vstream = index in R_s of the first row >= ptr[o], to the end of R_s    (stream start, length to the end)
//   horizontal arm exists iff block L(o,s) exists:
//     hmask   = bit i set iff row ptr[o]+i is in R_s
//     hres0   = index in R_s of the first row >= ptr[o]                       (SPEC: equals the vertical stream start)
//     hstream = index in C_s of the first column >= ptr[o+1]                  (SPEC: equals vres0 + popcount(vmask))
// and checks each SPEC claim against the actual lists. Counts of violations are returned (expected 0).
#pragma once
#include "analysis/supernode/plan.h"
#include "analysis/symbolic.h"
#include <string>
#include <vector>

struct SpecCheckMeta {
    std::string matrix = "-", ordering = "-";
    int width = 0;
    unsigned long long pool_addr = 327680;   // POOL_ADDR (SPEC 3.3)
    double max_work = 5e10;
};
struct SpecSubhead {                          // fields of one APPLY(s -> o), for the unit test
    unsigned s = 0, o = 0;
    bool vertical = false, horizontal = false;
    unsigned vmask = 0, hmask = 0;
    unsigned long long vres0 = 0, vstream = 0, vstream_len = 0, hres0 = 0, hstream = 0, hstream_len = 0;
    unsigned long long derived_hres0 = 0, derived_hstream = 0;   // what SPEC 5.3 would derive
    std::vector<unsigned> vpos, hpos;                              // target positions of the streamed vectors
};
struct SpecCheckResult {
    bool done = false;
    unsigned long long work = 0;
    // structure
    unsigned long long supernodes = 0, groups = 0, pairs = 0, arms_v = 0, arms_h = 0;
    unsigned long long arms_empty_stream = 0;          // an arm whose resident M is non-zero but whose stream is empty (SPEC 4.2 does not say)
    // violations (all expected 0)
    unsigned long long v_stream_not_in_target = 0;     // a streamed row/column has no position in the target panel (fill closure)
    unsigned long long v_hres_not_stream_prefix = 0;   // SPEC 5.3: horizontal resident start != vertical stream start, or count != popcount(hmask)
    unsigned long long v_hstream_derivation = 0;       // SPEC 5.3: horizontal stream start != vertical resident start + popcount(vmask)
    unsigned long long v_vres_not_contiguous = 0;      // resident vectors of the vertical arm are not the C_s entries inside cols(o), contiguous
    unsigned long long v_mask_popcount = 0;            // popcount(mask) > w_o or mask inconsistent with the resident count
    unsigned long long v_width = 0;                    // w > 16
    unsigned long long v_stream_not_suffix = 0;        // stream does not run from its start to the end of the panel list
    // informational
    unsigned long long arms_pos_over_65535 = 0;        // arms with a target position > 65535 (SPEC 5.4: must use segments)
    unsigned long long max_nvec = 0;                   // largest L shape in vectors (addresses)
    unsigned long long shapes_over_pool = 0;           // L shapes with n_vec > POOL_ADDR
    // SPEC 5.4 descriptor payload bytes (segment word = 4 bytes, split at 4095 vectors; position = 2 bytes, 2 per word; smaller per arm; no tag byte)
    unsigned long long desc_seg_bytes = 0, desc_pos_bytes = 0, desc_best_bytes = 0, arms_pos_chosen = 0, arms_seg_chosen = 0;
    // FACT bytes with 64-byte alignment (SPEC 3.2) and without
    unsigned long long fact_bytes_aligned = 0, fact_bytes_packed = 0;
    // address-based active set (SPEC 3.3): owners updated at least once resident on [first update, o]
    unsigned long long peak_addr_updated = 0, peak_addr_with_transient = 0;
    unsigned peak_addr_step = 0;
    // pool-capacity supplement (M-1 step 1 follow-up). The "peak moment" is the first step where the address occupancy including the
    // never-updated shape being factored (peak_addr_with_transient) is largest; all four numbers refer to the live set at that step.
    unsigned peak_step_transient = 0;
    unsigned long long peak_elem_bytes = 0;     // (a) FP32 bytes of the elements of the live L shapes (n_vec * w * 4)
    unsigned long long peak_addr_bytes = 0;     // (b) bytes by address (addresses * 64)
    unsigned long long peak_addr_w4 = 0;        // addresses occupied by L shapes of width <= 4 at that step ((c) = peak_addr_w4 / peak_addr_with_transient)
    unsigned long long packed_at_peak_step = 0; // addresses at the same step if every address held floor(16/w) vectors
    unsigned long long packed_peak = 0;         // (d) peak address occupancy under "floor(16/w) vectors per address" (own peak step)
    unsigned packed_peak_step = 0;
};
// If `fields` is non-null it receives the sub-head of every pair (unit tests only).
SpecCheckResult hislu_spec_check(const SupernodePlan&, const Symbolic_Matrix&, const char* out_dir, const SpecCheckMeta&,
                                 std::vector<SpecSubhead>* fields = nullptr);
