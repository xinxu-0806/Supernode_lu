// planner — static planner for the supernodal right-looking LU accelerator (docs/SPEC_v0.md v0.3, docs/ISA_v0.1.md + docs/ISA_v0.2_DELTA.md).
// Input: the output of the fixed preprocessing chain (HiSLU symbolic structure, supernode partition, BTF boundaries, FP32 entries).
// Output: L-shape structure (R_o, C_o), packed small BTF blocks, PIVCHK unit segments, a static pool allocation, MEMQ / COMPQ / DIAGQ binary streams and the FACT image.
// Early update only: every APPLY_GROUP(s) is issued right after TRSM(s); DIAG(s) runs on the diagonal unit from DIAGQ.
#pragma once
#include "analysis/supernode/plan.h"
#include "analysis/symbolic.h"
#include "isa.h"
#include <cstdint>
#include <string>
#include <vector>

struct Entry { uint32_t i, j; float v; };            // an entry of a BTF diagonal block in final (permuted) indices

struct PlanInput {
    unsigned n = 0;
    const Symbolic_Matrix* sym = nullptr;            // L+U structure of the diagonal blocks (sym_c_ptr, sym_r_idx, l_col_ptr, csr_*)
    const SupernodePlan* plan = nullptr;             // HiSLU supernode partition and block structure (make_supernode_plan)
    std::vector<unsigned> btf_bounds;                // BTF block boundaries in final order (size blocks+1); empty = one block
    const std::vector<Entry>* entries = nullptr;     // FP32 values to scatter into the FACT image (null: structure only)
};
struct PlanOptions {
    uint32_t pool_addrs = 294912;                    // POOL_ADDR, both groups together (SPEC 3.3)
    bool pack_btf = true;                            // SPEC 2.1: pack consecutive BTF blocks of size <= pack_max_block into supernodes of width <= pack_max_width
    uint32_t pack_max_block = 4, pack_max_width = 16;
    bool force_virtual_pool = false;                 // plan as if the pool were unbounded (estimate only, addresses are wrapped placeholders)
    bool run_static_check = true;
    enum AllocPolicy { FIRST_FIT, NEXT_FIT, EARLIEST_FREED };   // first-fit: lowest address; next-fit: rotating start; earliest-freed: the free block released earliest that fits
    AllocPolicy alloc_policy = NEXT_FIT;             // every policy falls back to first-fit when it finds no room
    double merge_alpha = 1;                          // default 1 (DECISIONS 2026-11-29); >= 0: merge a child supernode into its adjacent parent when width <= 16 and the added elements <= alpha x (elements of both); < 0: no merge step
    bool merge_same_region = false;                  // M1 study (2026-12-07): the relaxed merge never joins shapes of different ND regions (hislu_nested_node_to_region)
    bool merge_siblings = false;                     // I2: also merge two adjacent leaves with contiguous columns (same alpha rule)
    uint32_t unit_run_min = 16;                      // I1: only runs of at least this many consecutive 1x1 blocks go to PIVCHK (SPEC 2.8: 16)
    bool unit_btf_batch = true;                      // I1: such runs are not shapes; they are stored as unit segments and checked by PIVCHK (MEMQ)
    uint32_t ring_depth = isa::DEFAULT_RING;         // INV_RING_DEPTH R: DIAG k waits for TRSM k - R (ISA_v0.1 3)
    uint32_t interleave_window = 0;                  // M0b study (TASK_M0 1.3): > 0: after TRSM(s), hoist up to this many following independent instructions in front of APPLY_GROUP(s)
    uint32_t interleave_lat = 68;                    // the greedy hoists instructions until their estimated array cycles cover this many cycles (L_rmw)
    double order_block_frac = 0.9;                   // mode 2: blocks are cut at this fraction of POOL_ADDR; when the plan does not fit the real pool it is redone with 0.7 x the fraction (down to 0.1)
    uint32_t sb_vecs = 4096;                 // source-buffer size the allocation assumes (> SRC_BUF_VECS: model estimate only, the encoded slots wrap; run without the static check)
    uint32_t sb_policy = 0;                          // 0: next slot after the last region (ring pointer), 1: also try the slots just after every region in flight
    bool test_no_srcbuf = false;                     // M0 level tests: never allocate the source buffer (every APPLY_GROUP reads its source from the pool)
    bool test_no_groups = false;                     // M0 level tests (L2): drop every update (no APPLY_GROUP); DIAG and TRSM with their panels stay
    uint32_t order_mode = 4;                         // default 4 (DECISIONS 2026-12-06; was 0). Experiment K: 0 naive (s ascending), 1 by level of the update graph (s -> o), 2 by level inside blocks of consecutive shapes whose estimated pool footprint fits POOL_ADDR, 3 as 2 with every group split into the updates of the next level (first) and the rest, 4 list schedule inside the blocks of mode 2 (ls_* below)
    // order_mode 4 (opt1, 2026-12-06): list scheduling with the calibrated step costs (defaults = tools/cyclemodel/m0_kernel_opt3.cfg): the diagonal unit and the array
    // are simulated; when the unit is free it takes the DIAG (and so the TRSM order) with the longest remaining critical path among the shapes whose updates are all
    // placed; when the array is free it takes the ready COMPQ item (next TRSM in DIAG order, or an APPLY_GROUP whose TRSM has landed) with the longest remaining path
    uint32_t ls_T_diag_base = 114, ls_T_diag_per_w = 105, ls_T_diag_sq = 5, ls_T_diag_den = 2, ls_T_diag_w1 = 72, ls_O_diag = 24, ls_diag_overlap = 40;
    int32_t store_lead = -1;                         // -1 (default): 128 with order_mode 4, else 0. > 0 (opt1, 2026-12-06): a STORE goes into MEMQ in front of the first LOAD whose first use is at least this many COMP ordinals after the STORE's
                                                     // last use (0: STOREs only where a LOAD needs their addresses, the rest after the last LOAD; MemLoad and MemStore then do not overlap)
    uint32_t ls_O_op = 28, ls_O_tgt = 2, ls_L_rmw = 82, ls_dg_lat = 0;
    bool virtual_fallback = true;                    // when the real pool cannot hold the plan, plan again with the unbounded virtual pool (estimate only)
    std::string out_dir;                             // write memq.bin, compq.bin, diagq.bin, fact.bin, structure.bin, isa_regs.txt, target_ids.bin here (empty: nothing is written)
};
struct PlanReport {
    // structure
    uint64_t n = 0, nnz_LU = 0, supernodes_hislu = 0, supernodes = 0, small_blocks = 0, packs = 0, factors_before = 0, factors_after = 0;
    uint64_t groups = 0, targets = 0, arms_v = 0, arms_h = 0, loads = 0, stores = 0, comps = 0, diags = 0, pivchks = 0, unit_segments = 0;
    uint64_t sb_off_big = 0, sb_off_busy = 0, sb_beats = 0, pool_src_beats = 0;   // TRSMs without the source buffer: L-shape larger than it / no free region; APPLY inflow beats from the source buffer / from the pool
    uint64_t cp_waits_comp = 0, sb_enabled = 0, hoisted = 0, levels = 0, order_blocks = 0; double order_block_frac = 0; bool virtual_aliased = false;   // virtual_aliased: more than 2^20 shapes in use at once, placeholders reused (not representable)   // experiment K: number of levels (max over blocks for mode 2), number of blocks   // ISA_v0.2: COMPQ instructions with a CP wait, TRSMs with the source buffer, instructions moved by the interleaving
    uint64_t merged = 0, stored_elements = 0, inflow_beats = 0, merged_cross = 0;   // merged_cross: merges that joined two ND regions
    uint64_t closure_fill = 0, closure_sources = 0;
    uint64_t stored_elements_premerge = 0, merged_siblings = 0, unit_blocks = 0, blocks_size1 = 0;   // I2: elements before merging (strict storage); sibling merges; I1: 1x1 BTF blocks left to the batch check   // elements added by the symbolic closure after merging, shapes that had to propagate fill     // merges done, sum of n_vec x w over the shapes, inflow vectors of all arms
    uint64_t blocks_btf = 0, blocks_small = 0, blocks_packed = 0;   // BTF blocks, blocks of size <= pack_max_block, blocks that ended up in a pack
    // bytes (streams include the padding to 64 bytes)
    uint64_t mem_bytes = 0, comp_hdr_bytes = 0, comp_sub_bytes = 0, comp_desc_bytes = 0, comp_pad_bytes = 0, comp_bytes = 0, diag_bytes = 0;
    uint64_t fact_bytes = 0, total_bytes = 0; bool fits_7_5 = false;
    // pool
    uint64_t peak_addresses = 0, max_nvec = 0; bool pool_fit = false, virtual_pool = false; std::string pool_failure, policy_failure, policy_used;   // policy_used: the policy of the final allocation (first-fit after a fallback)
    uint64_t same_group_beats = 0, total_beats = 0;
    // static check
    bool static_ok = false, deadlock = false; uint64_t static_violations = 0, static_fact_reads_after_write = 0; std::string static_first_message;
    uint32_t final_ld = 0, final_st = 0, final_cp = 0, final_dg = 0, final_sr = 0;
    uint64_t scatter_missing = 0;                    // entries that did not fit the L-shape structure (must be 0)
    double seconds = 0;
};
struct PlanArtifacts {
    std::vector<uint32_t> memq, compq, diagq;        // padded to whole 64-byte bursts, END included
    std::vector<uint8_t> fact;                       // FACT image (64-byte aligned shapes, zero padding); empty without entries
    std::vector<uint32_t> first, width;              // per shape: first column, width
    std::vector<uint32_t> fact_off, pool_addr;       // per shape: FACT offset (64-byte units), pool address
    std::vector<uint32_t> R_len, C_len;              // |R_o|, |C_o|
    std::vector<char> packed;                        // shape is a packed BTF supernode
    std::vector<char> merged_cross;                  // shape came out of a merge across ND regions
    std::vector<uint8_t> diag_w;                     // width of the largest diagonal block: the largest BTF block for packs, otherwise the width
    std::vector<uint32_t> target_ids;                // shape index (= DIAG / TRSM ordinal - 1) of the target of every target record, in COMPQ order (= target_ids.bin)
    std::vector<uint64_t> pair_ptr;                  // M1 model (2026-12-06): updates s -> o of every source s: [pair_ptr[s], pair_ptr[s + 1])
    std::vector<uint32_t> pair_tgt, pair_beats, pair_pre;   // target o, inflow beats, resident rows of the pair's arms
    std::vector<uint32_t> ldord, stord, ford, gord;  // 1-based LOAD / STORE ordinals; COMP ordinals (CP values) of TRSM / APPLY_GROUP (gord 0: no group)
    std::vector<uint32_t> unit_first, unit_n, unit_off;   // PIVCHK unit segments: first column, number of 1x1 blocks, FACT offset (64-byte units)
};
PlanReport run_planner(const PlanInput& in, const PlanOptions& opt, PlanArtifacts* art = nullptr);
