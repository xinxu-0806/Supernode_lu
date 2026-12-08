// check — host-side FP64 checks of a golden result (SPEC_v0 section 10): factor error against the matrix that was factored, dense FP64 LU reference for small matrices,
// FP64 iterative refinement with the residual of FLUME paper_suite_16t_timer.cpp (b = A*1, ||Ax-b||_inf / (||A||_inf ||x||_inf + ||b||_inf), original A, <= 1e-8, <= 10 refinement steps).
// Transformation (docs/ARITH_ORDER.md section 1):  A x = b  <=>  M^T u = rhs',  M[i][k] = A[old][c] * rs[old] * cs[c] with old = row_perm[perm[k]], i = inv[c], u[k] = z[perm[k]], z = x / cs.
#pragma once
#include "matrix.h"
#include <cstdint>
#include <string>
#include <vector>

namespace check {
struct Structure {
    uint32_t n = 0, T = 0;
    struct Shape { uint32_t first, w, fact_off, pool, nR, nC, packed; };
    std::vector<Shape> shapes; std::vector<uint64_t> rptr, cptr; std::vector<uint32_t> ridx, cidx;     // R and C lists of every shape
    struct Unit { uint32_t first, n, fact_off; };   // PIVCHK unit segment: n 1x1 blocks from column `first`, n FP32 pivots at fact_off (64-byte units)
    std::vector<Unit> units;
    bool load(const std::string& path);
    uint64_t image_bytes() const { uint64_t u = 0; for (auto& s : shapes) u = std::max<uint64_t>(u, uint64_t(s.fact_off) + (uint64_t(s.w + s.nR + s.nC) * s.w * 4 + 63) / 64);
        for (auto& x : units) u = std::max<uint64_t>(u, uint64_t(x.fact_off) + (uint64_t(x.n) * 4 + 63) / 64); return u * 64; }
};
struct Precond {
    uint32_t n = 0, nb = 0; std::vector<uint32_t> perm, row_perm, bounds; std::vector<double> row_scale, col_scale; std::vector<uint32_t> inv;
    bool load(const std::string& path);
};
struct Csc { std::vector<uint64_t> ptr; std::vector<uint32_t> idx; std::vector<double> val; };
// the L\U layout of an image as two column-compressed matrices: lower = entries strictly below the diagonal, upper = on and above the diagonal (explicit zeros dropped)
struct Split { Csc lower, upper; uint32_t n = 0; };
Split extract(const Structure& s, const uint8_t* image);
// every entry of the L\U layout whose FP32 bit pattern is not +-0, sorted by (column, row): layout-independent bit comparison of two results
struct Entry32 { uint32_t row, col, bits; bool operator==(const Entry32& o) const { return row == o.row && col == o.col && bits == o.bits; } };
std::vector<Entry32> entries32(const Structure& s, const uint8_t* image);
struct Report {
    double norm_M = 0;                       // ||M||_inf of the matrix that was factored (FP32-rounded scaled diagonal blocks)
    double factor_err_probe = 0;             // max over 3 random +-1 vectors of ||(M - L U) x||_inf / (||M||_inf ||x||_inf)
    bool dense_done = false; double dense_recon = 0, dense_vs_ref = 0;   // n <= dense limit: max|M - L U| / max|M| and max|[L\U]_32 - [L\U]_64| / max|[L\U]_64| against the FP64 dense LU
    double res0 = 0; std::vector<double> res;   // residual after the initial solve and after each refinement step
    int iterations = -1;                     // refinement steps needed to reach <= 1e-8 (-1: not reached in 10)
    double res_final = 0; bool pass = false; double x_err_inf = 0;    // x vs the all-ones solution (b = A*1)
    uint64_t missing_diag = 0, nonfinite_values = 0;   // U diagonal entries that are zero or absent in the result; non-finite values in L, U
    // GMRES-IR (only when the plain refinement does not reach 1e-8, or when forced): FP64 FGMRES on A d = r, right-preconditioned by the FP32 factors, restart 30, outer <= 10
    bool gm_ran = false; int gm_outer = -1; uint64_t gm_inner = 0; double gm_res_final = 0; bool gm_pass = false; std::vector<double> gm_res;
    // diagnostics (item C): |U_kk| range, max|L|, max|U|, max|M|, max|A|, ||1^T A||_inf, ||A 1||_inf, ||A||_inf, first non-finite value in the initial host solve
    double u_diag_min = 0, u_diag_max = 0, max_L = 0, max_U = 0, max_M = 0, max_A = 0, norm_1TA = 0, norm_A1 = 0, norm_A = 0;
    std::string first_overflow = "-";
    std::string rhs_used = "A*1";            // "A*1", or "A*v (A*1 = 0)" when ||A 1||_inf = 0 (DECISIONS 2026-11-29), or "A*v" when requested        // "<pass> k=<final index> col=<original column>" or "-"
    std::string note;
};
// A: original matrix (explicit zeros kept), image: result image, init_image: the FACT image before the run (defines M). dense_limit: largest n for the dense reference.
// rhs_alt: b = A v with v_i = 1 + (i mod 10) / 10 instead of A 1 (diagnostics only; the acceptance definition is b = A 1)
Report evaluate(const SparseMatrix& A, const Structure& st, const Precond& pc, const uint8_t* image, const uint8_t* init_image, uint32_t dense_limit, int max_refine, bool gmres_always = false, bool rhs_alt = false);
}  // namespace check
