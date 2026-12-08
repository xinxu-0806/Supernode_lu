// golden — executes the binary MEMQ / COMPQ / DIAGQ streams (ISA_v0.1) and the FACT image bit-exactly (SPEC_v0 v0.3 section 4, docs/ARITH_ORDER.md).
// It decodes the words (isa.h), models the three in-order queues with the LD/ST/CP/DG/SR counters, the on-chip pool (both groups, one 16-lane vector per address),
// the inverse ring buffer (R slots) and the source buffer (4096 vectors), and returns the result image and the zero-pivot log. It does not use any planner data structure.
#pragma once
#include "isa.h"
#include <cstdint>
#include <string>
#include <vector>

namespace golden {
struct Options {
    bool substitution = false;        // comparison only: panel solves by substitution instead of the explicit inverses (not in the hardware)
    bool scalar = false;              // scalar primitives (fp_prims.h) instead of the AVX-512 array engine; results must be identical
    int schedule = 0;                 // queue priority: 0 MEMQ, DIAGQ, COMPQ (exposes missing SR / CP waits); 1 COMPQ, DIAGQ, MEMQ (missing LD waits); 2 DIAGQ, COMPQ, MEMQ
    uint32_t pool_group_addrs = 147456;
    uint32_t ring_depth = 8;          // INV_RING_DEPTH (isa_regs.txt)
    bool pivot_threshold = false;     // PIVOT_MODE: false = replace only exact +-0, true = |p| < floor
    float pivot_floor = 1e-13f;
    bool factor_noop = false;         // shell test only: DIAG and TRSM leave the shape unchanged, PIVCHK leaves the values unchanged (the shell's placeholder); not the SPEC semantics
    bool check_hazards = true;        // golden-only checks on the pool (overlapping LOAD, stale reads); the hardware has none of them
};
struct ZeroPivot { uint32_t column, kind; };         // kind 1: replaced, 2: non-finite pivot
struct Result {
    bool ok = false;                  // both queues reached END without a decode, range or hazard error
    uint32_t status = 0;              // LOG word 0 as in ISA_v0 8.2: bit0 done, bit1 non-finite seen, bit2 illegal opcode / reserved bit, bit3 out of range
    std::string error;                // first error with the queue word position
    uint32_t err_mem_pos = 0xFFFFFFFFu, err_comp_pos = 0xFFFFFFFFu, err_diag_pos = 0xFFFFFFFFu;
    uint32_t ld = 0, st = 0, cp = 0, dg = 0, sr = 0;   // final counters
    uint64_t loads = 0, stores = 0, diags = 0, trsms = 0, groups = 0, targets = 0, pivchks = 0;
    uint64_t array_beats = 0;         // vectors streamed through the array (APPLY arms and TRSM panels)
    uint64_t srcbuf_groups = 0;       // APPLY_GROUPs whose source vectors were read from the source buffer (n_vec <= 4096)
    uint64_t nonfinite = 0;           // non-finite values produced (LOG word 2)
    std::vector<ZeroPivot> pivots;    // LOG zero-pivot records
    std::vector<uint8_t> image;       // result image (same layout as the FACT image)
};
Result run(const uint32_t* mem, size_t mem_words, const uint32_t* comp, size_t comp_words, const uint32_t* diag, size_t diag_words, const uint8_t* fact, size_t fact_bytes, const Options& opt);

// building blocks exposed for the self-tests
struct Dense { float a[16][16]; };    // a[row][col]
// diagonal unit on a w x w block: LU without pivoting in place, and the two triangular inverses (ARITH_ORDER.md section 3). Returns the number of replaced / non-finite pivots through the vectors.
void diag_unit(Dense& d, int w, uint32_t col0, const Options& opt, Dense& linv, Dense& uinv, std::vector<ZeroPivot>& piv, uint64_t& nonfinite);
// out[x] = tree16( M[x][k] * in[k] ), M given row-major as m[x][k]; scalar and AVX-512 versions (bit-identical, tested)
void array_scalar(const float m[16][16], int rows, int w_in, const float* in, float* out);
void array_avx(const float m[16][16], int rows, int w_in, const float* in, float* out);
void set_ftz_daz();
}  // namespace golden
