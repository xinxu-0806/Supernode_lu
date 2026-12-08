// static_check — checks an ISA_v0.2 stream triple (docs/ISA_v0.1.md section 9, docs/ISA_v0.2_DELTA.md) by decoding the binary words only.
#pragma once
#include "isa.h"
#include <string>
#include <vector>

struct StaticCheckOptions {
    uint32_t group_addrs = 147456;      // addresses per pool group (POOL_ADDR / 2)
    uint32_t ring_depth = isa::DEFAULT_RING;   // INV_RING_DEPTH
    bool virtual_pool = false;          // pool addresses are wrapped placeholders: skip overlap/bounds checks
    bool deep = true;                   // expand descriptors and check the canonical choice (tie -> segments)
    uint64_t fact_units = 0;            // FACT size in 64-byte units (0 = do not check hbm addresses)
    bool mem_only = false;              // M0 level 1 (MEMQ only, COMPQ / DIAGQ = END): loads need not equal TRSMs and DIAGs
    size_t max_messages = 20;
};
struct StaticCheckResult {
    bool ok = false;
    bool deadlock = false, ring_overwrite = false, pairing = false;   // pairing: a TRSM differs from its DIAG
    std::string deadlock_detail;
    uint64_t loads = 0, stores = 0, pivchks = 0, trsms = 0, diags = 0, groups = 0, targets = 0;
    uint32_t final_ld = 0, final_st = 0, final_cp = 0, final_dg = 0, final_sr = 0;
    uint64_t violations = 0, uncovered_reads = 0;   // uncovered_reads: reads whose last writer no wait covers (ISA_v0.2 1.1)
    uint64_t fact_reads_after_write = 0;             // LOAD / PIVCHK reading FACT units a STORE or PIVCHK wrote earlier in the run (FACT is overwritten in place)
    std::vector<std::string> messages;                // first max_messages violations
    uint64_t mem_words = 0, comp_words = 0, diag_words = 0;   // words up to and including END
    uint64_t hdr_bytes = 0, subhead_bytes = 0, desc_bytes = 0;   // COMPQ split (headers incl. waits and group headers, sub-heads, descriptors)
    uint64_t memq_bytes = 0, diagq_bytes = 0;
    uint64_t same_group_beats = 0, total_beats = 0;   // inflow vectors of arms with same_group = 1 / all arms
    uint64_t peak_addresses = 0;                      // largest number of live pool addresses (real pool only)
};
StaticCheckResult static_check(const uint32_t* mem, size_t mem_words, const uint32_t* comp, size_t comp_words, const uint32_t* diag, size_t diag_words, const StaticCheckOptions& opt);
