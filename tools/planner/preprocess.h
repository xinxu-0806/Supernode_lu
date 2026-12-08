// preprocess — the fixed host preprocessing chain (SPEC_v0 section 2) with numeric values:
// read .mtx -> MC64-style matching and scaling -> BTF + dense-last (c) + ND -> BTF diagonal-block pattern -> symbolic fill -> supernodes (W) -> FP32 entries.
// Mirrors plan_stats.cpp (pattern part) and HiSLU's match_and_scale / reorder_btf (numeric part: src/preprocessing/matching.cpp:559, preprocessing.cpp:100).
//
// Internal factored matrix (transpose of the matched matrix, see docs/ARITH_ORDER.md section 1):
//   M[i][k] = A[ row_perm[perm[k]] ][ perm[i]... ] -- precisely: for original entry A[old][c] with k = the final index of matched row r (perm[k] = r, row_perm[r] = old)
//   and i = inv[c], M[i][k] = A[old][c] * (row_scale[old] * col_scale[c]).  Entries outside the diagonal BTF blocks stay out (they belong to the triangular solve).
#pragma once
#include "matrix.h"
#include "mm_reader.h"
#include "planner.h"
#include <memory>
#include <sstream>
#include <string>
#include <vector>

struct PreOptions { bool btf = true; bool dense_last = true; double dense_factor = 10.0; int width = 16; bool drop_zeros = false; bool want_entries = true; };
struct Preprocessed {
    Preprocessed() : out(), err() {}
    std::ostringstream out, err;
    SparseMatrix A;                                  // original matrix (explicit zeros kept)
    MmInfo info;
    std::vector<unsigned> row_perm; std::vector<double> row_scale, col_scale;   // matching: matched row r is original row row_perm[r]; scales indexed by original row / column
    std::vector<int> perm;                           // perm[new] = old index in the matched matrix
    std::vector<unsigned> inv;                       // inv[old] = new
    std::vector<unsigned> bounds;                    // BTF block boundaries in the final order
    std::unique_ptr<Symbolic_Matrix> sym;
    SupernodePlan plan;
    std::vector<Entry> entries;                      // FP32-rounded values of the diagonal BTF blocks, final indices (row i, column k)
    unsigned long long entries_nonfinite = 0, pattern_mismatch_columns = 0, off_block_entries = 0;
    unsigned long long dense_moved = 0;
    double t_read = 0, t_match = 0, t_order = 0, t_fill = 0, t_plan = 0;
    std::string status_text;
};
// returns 0 ok, 1 error, 3 skipped (complex etc.), 4 skipped (beyond HiSLU's 32-bit limit); pre.status_text explains
int preprocess_matrix(const std::string& mtx, const PreOptions& opt, Preprocessed& pre);
// serialises what the golden needs to rebuild the transformation: n, perm, row_perm, row_scale, col_scale, bounds
bool write_precond(const std::string& path, const Preprocessed& pre);
