// Self-test for row_compressed_stats (Task 00b). Scalar structures are built by hand; every expected number below is
// derived by hand in the comments, not by running the code.
#undef NDEBUG
#include "row_compressed_stats.h"
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

static int checks = 0;
#define EXPECT(cond, what) do { ++checks; if (!(cond)) { std::printf("CHECK FAILED: %s  (%s:%d)\n", what, __FILE__, __LINE__); std::exit(1); } } while (0)
static bool near(double a, double b) { return a - b < 1e-6 && b - a < 1e-6; }

// A scalar structure (set of (row, col) entries, diagonal included) plus the plan HiSLU would derive from it.
struct Example {
    std::ostringstream out, err;
    Symbolic_Matrix sym;
    SupernodePlan plan;
    long long nnz = 0;
    Example(std::vector<int> ptr, const std::set<std::pair<int, int>>& e) : sym(unsigned(ptr.back()), out, err) {
        const int n = ptr.back(), S = int(ptr.size()) - 1;
        // symbolic matrix: columns hold all rows (upper and lower), CSR holds the strict upper part
        sym.sym_c_ptr.assign(n + 1, 0); sym.l_col_ptr.assign(n, 0);
        for (int c = 0; c < n; ++c) {
            for (int r = 0; r < n; ++r) if (e.count({r, c})) { if (r == c) sym.l_col_ptr[c] = sym.sym_r_idx.size(); sym.sym_r_idx.push_back(r); }
            sym.sym_c_ptr[c + 1] = sym.sym_r_idx.size();
        }
        sym.csr_r_ptr.assign(n + 1, 0);
        for (int r = 0; r < n; ++r) { for (int c = r + 1; c < n; ++c) if (e.count({r, c})) sym.csr_c_idx.push_back(c); sym.csr_r_ptr[r + 1] = sym.csr_c_idx.size(); }
        sym.nnz = sym.sym_r_idx.size(); nnz = e.size();
        // plan: block (r, s) exists iff some entry lies in rows of r and columns of s
        plan.ptr = ptr;
        for (int s = 0; s < S; ++s) plan.width.push_back(ptr[s + 1] - ptr[s]);
        plan.block_ptr.push_back(0);
        size_t off = 0;
        for (int s = 0; s < S; ++s) {
            for (int r = 0; r < S; ++r) {
                bool any = false;
                for (int c = ptr[s]; c < ptr[s + 1] && !any; ++c) for (int x = ptr[r]; x < ptr[r + 1]; ++x) if (e.count({x, c})) { any = true; break; }
                if (any) { plan.block_rows.push_back(r); plan.offsets.push_back(off); off += size_t(plan.width[r]) * plan.width[s]; }
            }
            plan.block_ptr.push_back(plan.block_rows.size());
        }
    }
};
static std::set<std::pair<int, int>> dense_blocks(const std::vector<int>& ptr, const std::vector<std::pair<int, int>>& blocks) {  // blocks as (row block, col block)
    std::set<std::pair<int, int>> e;
    for (auto b : blocks) for (int r = ptr[b.first]; r < ptr[b.first + 1]; ++r) for (int c = ptr[b.second]; c < ptr[b.second + 1]; ++c) e.insert({r, c});
    return e;
}

int main() {
    RowCompressedMeta meta;
    // ---- 5x5: widths 2,3, all blocks present and full. ----
    //  S0: Lrows {2,3,4}, Ucols {2,3,4}; S1: none. V = 4+6+6+9 = 25; V_row = (2+3+3)*2 + (3+0+0)*3 = 16+9 = 25.
    //  Only APPLY(S0->S1): vertical arm rows {2,3,4} -> positions 0,1,2 of S1's diagonal rows = 1 segment; no horizontal arm
    //  (no columns right of S1). So 1 APPLY, 1 segment (8 bytes), mean = p50 = p99 = max = 1. Block storage: 1 segment.
    {
        std::vector<int> ptr{0, 2, 5};
        Example x(ptr, dense_blocks(ptr, {{0, 0}, {1, 0}, {0, 1}, {1, 1}}));
        meta.nnz_LU = x.nnz;
        auto r = hislu_row_compressed_stats(x.plan, x.sym, nullptr, meta);
        EXPECT(x.nnz == 25, "5x5 nnz(L+U) = 25");
        EXPECT(r.V == 25 && r.V_row == 25, "5x5 V = V_row = 25");
        EXPECT(r.applies == 1 && r.segments_done && r.unmapped == 0, "5x5 one APPLY, all rows mapped");
        EXPECT(r.compressed.total == 1 && r.compressed.row_total == 1 && r.compressed.col_total == 0, "5x5 compressed segments 1 (row arm)");
        EXPECT(r.block.total == 1 && r.compressed.mean == 1.0 && r.compressed.p50 == 1 && r.compressed.p99 == 1 && r.compressed.max == 1, "5x5 distribution");
        // Task 00c. E = lrows*ucols = 3*3 = 9 (= E_row for full blocks); update MACs = 9 * w0 = 18.
        EXPECT(r.E == 9 && r.E_row == 9 && r.macs == 18 && r.macs_row == 18, "5x5 E, E_row, update MACs");
        // The single segment is (source start w0+0 = 2, target start 0, length 3). A = 8 bytes; B = 4 (fits 12/12/8 bits);
        // C = 3 streamed rows * 2 bytes = 6; D = 16 (one APPLY) + 4*(|Lrows_0|+|Ucols_0| = 3+3) = 40 (tables 24). V_row*4 = 100.
        EXPECT(r.encA == 8 && r.encB == 4 && r.encB_small == 1 && r.encB_large == 0, "5x5 encodings A and B");
        EXPECT(r.encC == 6 && r.encC_entries == 3 && r.encC_entries32 == 0, "5x5 encoding C");
        EXPECT(r.encD == 40 && r.encD_tables == 24, "5x5 encoding D");
        // Mixed E: one arm, B = 4 bytes vs C = 6 bytes -> B, 4 + 1 tag byte = 5.
        EXPECT(r.encE == 5 && r.arms == 1 && r.arms_B == 1 && r.arms_C == 0, "5x5 mixed encoding E");
        // Row-compressed active set: only S1 is updated (resident on [0,1]), L-shape elements (3+0+0)*3 = 9 at step 0; S1 has no tables.
        EXPECT(r.peak_row_elems == 9 && r.peak_row_step == 0 && r.tables_at_peak == 0 && r.tables_max == 0, "5x5 active-set peak and tables");
    }
    // ---- 7x7 (DESIGN_v0 section 5): widths 2,1,2,2; block columns S0 {0,2,3}, S1 {1,2}, S2 {0,1,2,3}, S3 {0,2,3}; blocks full. ----
    //  Lrows: S0 {3,4,5,6}, S1 {3,4}, S2 {5,6}, S3 {}. Ucols: S0 {3,4,5,6}, S1 {3,4}, S2 {5,6}, S3 {}.
    //  V_row = (2+4+4)*2 + (1+2+2)*1 + (2+2+2)*2 + (2)*2 = 20+5+12+4 = 41 = V (full blocks); nnz(L+U) = 41.
    //  APPLY pairs (4): S0->S2: vertical rows {3,4,5,6} -> positions 0..3 of S2's [diag rows 3,4 | Lrows 5,6] = 1 segment (2,0,4 in the
    //  document's panel-local numbering); horizontal cols {5,6} -> positions 0,1 of Ucols_S2 = 1 segment. => 2
    //  S0->S3: vertical rows {5,6} -> diag rows of S3 = 1; horizontal: no column right of S3 => 1
    //  S1->S2: vertical rows {3,4} -> diag rows of S2 = 1 => 1.   S2->S3: vertical rows {5,6} => 1.
    //  Total 5 segments (row arm 4, column arm 1) = 40 bytes; per-APPLY {2,1,1,1}: mean 1.25, p50 (rank 2 of 4) = 1,
    //  p99 (rank 4) = 2, max 2. Block storage gives the same 5.
    {
        std::vector<int> ptr{0, 2, 3, 5, 7};
        Example x(ptr, dense_blocks(ptr, {{0,0},{2,0},{3,0}, {1,1},{2,1}, {0,2},{1,2},{2,2},{3,2}, {0,3},{2,3},{3,3}}));
        meta.nnz_LU = x.nnz;
        std::string dir = "outrc7"; std::system(("mkdir -p " + dir).c_str());
        auto r = hislu_row_compressed_stats(x.plan, x.sym, dir.c_str(), meta);
        EXPECT(x.nnz == 41 && r.V == 41 && r.V_row == 41, "7x7 V = V_row = nnz = 41");
        EXPECT(r.applies == 4 && r.segments_done && r.unmapped == 0, "7x7 four APPLYs");
        EXPECT(r.compressed.total == 5 && r.compressed.row_total == 4 && r.compressed.col_total == 1, "7x7 compressed segments 5 (4 row + 1 col)");
        EXPECT(r.block.total == 5, "7x7 block segments 5");
        EXPECT(near(r.compressed.mean, 1.25) && r.compressed.p50 == 1 && r.compressed.p99 == 2 && r.compressed.max == 2, "7x7 distribution 1.25 / 1 / 2 / 2");
        EXPECT(r.compressed.total * 8 == 40, "7x7 instruction bytes = 40");
        // Task 00c. E = 4*4 + 2*2 + 2*2 = 24 = E_row; update MACs 16*2 + 2*2*1 + 2*2*2 = 44.
        EXPECT(r.E == 24 && r.E_row == 24 && r.macs == 44 && r.macs_row == 44, "7x7 E, E_row, update MACs");
        //  Segments (source start, target start, length): S0->S2 rows (2,0,4), cols (2,0,2); S0->S3 rows (4,0,2);
        //  S1->S2 rows (1,0,2) (w1 = 1); S2->S3 rows (2,0,2).  A = 5*8 = 40.  B: all fit -> 5*4 = 20.
        //  C: streamed entries 6+2+2+2 = 12, all positions <= 3 -> 24 bytes.  D: 16*4 = 64 + 4*(8+4+4+0) = 128 (tables 64).
        //  V_row*4 = 164. Active set: updated owners S2 [0,2] = 12 elements, S3 [0,3] = 4 -> peak 16 at step 0;
        //  tables then: S2 has 2+2 = 4 entries, S3 0 -> 16 bytes; the largest over all steps is the same 16 bytes.
        EXPECT(r.encA == 40 && r.encB == 20 && r.encB_small == 5 && r.encB_large == 0, "7x7 encodings A and B");
        EXPECT(r.encC == 24 && r.encC_entries == 12 && r.encC_entries32 == 0, "7x7 encoding C");
        EXPECT(r.encD == 128 && r.encD_tables == 64, "7x7 encoding D");
        //  Mixed E: 5 arms, each has B = C = 4 bytes except S0->S2 rows (B 4, C 8): ties take B, so every arm takes B: 5*(4+1) = 25.
        EXPECT(r.encE == 25 && r.arms == 5 && r.arms_B == 5 && r.arms_C == 0, "7x7 mixed encoding E (ties take B)");
        EXPECT(r.peak_row_elems == 16 && r.peak_row_step == 0 && r.tables_at_peak == 16 && r.tables_max == 16, "7x7 active-set peak and tables");
        {   // lowered limits sit exactly on segment values: B limits len <= 2, src <= 2; C limit position <= 2
            RowCompressedMeta lim = meta; lim.b_len_max = 2; lim.b_src_max = 2; lim.c_pos_max = 2;
            auto q = hislu_row_compressed_stats(x.plan, x.sym, nullptr, lim);
            //  B: (2,0,4) length 4 > 2 -> 8; (2,0,2) is exactly on both limits -> 4; (4,0,2) source 4 > 2 -> 8; (1,0,2) -> 4; (2,0,2) -> 4: 28 bytes (3 small, 2 large).
            EXPECT(q.encB == 28 && q.encB_small == 3 && q.encB_large == 2, "7x7 encoding B with lowered limits (8-byte fallback)");
            //  C: only the target position 3 of S0->S2 (rows 3,4,5,6 -> positions 0..3) exceeds 2 (position 2 is on the limit): 11*2 + 4 = 26 bytes, 1 of 12 entries.
            EXPECT(q.encC == 26 && q.encC_entries32 == 1 && q.encC_entries == 12, "7x7 encoding C with lowered limit (32-bit fallback)");
            //  Mixed E with the lowered limits: S0->S2 rows B 8 vs C 10 -> B 9; S0->S2 cols B 4 vs C 4 -> B 5; S0->S3 rows B 8 vs C 4 -> C 5;
            //  S1->S2 rows B 4 vs C 4 -> B 5; S2->S3 rows B 4 vs C 4 -> B 5. Total 29, 4 arms chose B and 1 chose C.
            EXPECT(q.encE == 29 && q.arms == 5 && q.arms_B == 4 && q.arms_C == 1, "7x7 mixed encoding E with lowered limits");
        }
        // CSV: header and row have the same number of columns
        auto commas = [](const std::string& l) { size_t n = 0; for (char c : l) n += c == ','; return n; };
        FILE* cf = std::fopen("outrc7/row_compressed_row.csv", "r"); char l1[4096] = {0}, l2[4096] = {0};
        if (cf) { std::fgets(l1, sizeof l1, cf); std::fgets(l2, sizeof l2, cf); std::fclose(cf); }
        EXPECT(commas(l1) > 40 && commas(l1) == commas(l2), "7x7 CSV header and row have the same number of columns");
        FILE* f = std::fopen("outrc7/row_compressed.txt", "r"); char buf[4096] = {0}; if (f) { std::fread(buf, 1, sizeof buf - 1, f); std::fclose(f); }
        std::string txt(buf);
        EXPECT(txt.find("V=41 V_row=41 nnz_LU=41 V_row/V=1.000000 V_row/nnz_LU=1.000000") != std::string::npos, "7x7 summary line");
        EXPECT(txt.find("row_compressed: segments total=5 (row arm 4, col arm 1) bytes(x8)=40 mean=1.2500 p50=1 p99=2 max=2") != std::string::npos, "7x7 compressed line");
    }
    // ---- 6x6 with partially filled blocks (compression changes the numbers); widths 2,2,2. ----
    //  Entries: diagonal blocks full; L: col0 rows {2,4}, col1 rows {2,4}, col2 {4}, col3 {4}; U: row0 cols {2,4}, row1 {2,4}, rows 2,3 cols {4,5}.
    //  nnz(L+U) = 12 + 6 + 8 = 26. Blocks: every block column has block rows {0,1,2} -> V = 3*12 = 36.
    //  Lrows: S0 {2,4}, S1 {4}, S2 {}; Ucols: S0 {2,4}, S1 {4,5}, S2 {}. V_row = (2+2+2)*2 + (2+1+2)*2 + (2)*2 = 12+10+4 = 26.
    //  APPLY(S0->S1): vertical rows {2,4}: row 2 -> position 0, row 4 -> w+0 = 2 (Lrows_S1 = {4}): positions 0,2 are not consecutive
    //   => 2 segments; horizontal cols {4} -> position 0 of Ucols_S1 {4,5} => 1. Total 3. Block storage: S blocks {1,2} -> T blocks {1,2}
    //   positions 0,1 => 1; horizontal block {2} -> {2} => 1. Total 2.
    //  APPLY(S0->S2): vertical rows {4} -> diag position 0 => 1 (horizontal: no columns right of S2). Block 1.
    //  APPLY(S1->S2): vertical rows {4} => 1. Block 1.
    //  Compressed: 3 APPLYs, per-APPLY {3,1,1}: total 5 (row 4, col 1), mean 5/3, p50 1, p99 3, max 3, 40 bytes.
    //  Block:      per-APPLY {2,1,1}: total 4 (row 3, col 1), mean 4/3, p50 1, p99 2, max 2, 32 bytes.
    std::set<std::pair<int, int>> sparse6;
    {
        for (int b = 0; b < 3; ++b) for (int r = 2 * b; r < 2 * b + 2; ++r) for (int c = 2 * b; c < 2 * b + 2; ++c) sparse6.insert({r, c});
        for (int c : {0, 1}) { sparse6.insert({2, c}); sparse6.insert({4, c}); }
        for (int c : {2, 3}) sparse6.insert({4, c});
        for (int r : {0, 1}) { sparse6.insert({r, 2}); sparse6.insert({r, 4}); }
        for (int r : {2, 3}) { sparse6.insert({r, 4}); sparse6.insert({r, 5}); }
        std::vector<int> ptr{0, 2, 4, 6};
        Example x(ptr, sparse6);
        meta.nnz_LU = x.nnz;
        auto r = hislu_row_compressed_stats(x.plan, x.sym, nullptr, meta);
        EXPECT(x.nnz == 26, "sparse 6x6 nnz(L+U) = 26");
        EXPECT(r.V == 36 && r.V_row == 26, "sparse 6x6 V = 36, V_row = 26");
        EXPECT(r.applies == 3 && r.unmapped == 0, "sparse 6x6 three APPLYs");
        EXPECT(r.compressed.total == 5 && r.compressed.row_total == 4 && r.compressed.col_total == 1, "sparse 6x6 compressed segments 5");
        EXPECT(near(r.compressed.mean, 5.0 / 3) && r.compressed.p50 == 1 && r.compressed.p99 == 3 && r.compressed.max == 3, "sparse 6x6 compressed distribution");
        EXPECT(r.block.total == 4 && r.block.row_total == 3 && r.block.col_total == 1, "sparse 6x6 block segments 4");
        EXPECT(near(r.block.mean, 4.0 / 3) && r.block.p50 == 1 && r.block.p99 == 2 && r.block.max == 2, "sparse 6x6 block distribution");
        EXPECT(r.compressed.total * 8 == 40 && r.block.total * 8 == 32, "sparse 6x6 bytes 40 vs 32");
        // Task 00c. Padded blocks: S0 has L blocks {1,2} (4 rows) and U blocks {1,2} (4 cols), S1 2x2: E = 16 + 4 = 20, MACs = 16*2 + 4*2 = 40.
        // Row-compressed: |Lrows|*|Ucols| = 2*2 + 1*2 = 6, MACs 4*2 + 2*2 = 12.
        EXPECT(r.E == 20 && r.E_row == 6 && r.macs == 40 && r.macs_row == 12, "sparse 6x6 E, E_row, update MACs");
        // Segments: S0->S1 rows (2,0,1) and (3,2,1), cols (1,0,1); S0->S2 rows (3,0,1); S1->S2 rows (2,0,1). A = 40, B = 20.
        // C: 3 + 1 + 1 = 5 entries = 10 bytes. D = 16*3 + 4*(2+2 + 1+2) = 76 (tables 28). V_row*4 = 104.
        EXPECT(r.encA == 40 && r.encB == 20 && r.encB_small == 5, "sparse 6x6 encodings A and B");
        EXPECT(r.encC == 10 && r.encC_entries == 5 && r.encD == 76 && r.encD_tables == 28, "sparse 6x6 encodings C and D");
        // Mixed E: S0->S1 rows B 8 vs C 4 -> C 5; S0->S1 cols B 4 vs C 2 -> C 3; S0->S2 rows B 4 vs C 2 -> C 3; S1->S2 rows -> C 3. E = 14, 4 arms all C.
        EXPECT(r.encE == 14 && r.arms == 4 && r.arms_B == 0 && r.arms_C == 4, "sparse 6x6 mixed encoding E");
        // Active set: S1 [0,1] = (2+1+2)*2 = 10, S2 [0,2] = 4 -> 14 at step 0; tables: S1 has 1+2 = 3 entries -> 12 bytes at the peak and max.
        EXPECT(r.peak_row_elems == 14 && r.peak_row_step == 0 && r.tables_at_peak == 12 && r.tables_max == 12, "sparse 6x6 active-set peak and tables");
        // work cap: a tiny cap aborts the segment pass but V_row is still computed
        RowCompressedMeta tiny = meta; tiny.max_work = 1;
        auto a = hislu_row_compressed_stats(x.plan, x.sym, nullptr, tiny);
        EXPECT(!a.segments_done && a.V_row == 26 && a.compressed.total == 0, "work cap aborts the segment pass, V_row kept");
        EXPECT(a.E == 20 && a.E_row == 6, "work cap: E and E_row are still computed");
        std::system("mkdir -p outrcab");
        hislu_row_compressed_stats(x.plan, x.sym, "outrcab", tiny);
        auto commas = [](const std::string& l) { size_t n = 0; for (char c : l) n += c == ','; return n; };
        FILE* cf = std::fopen("outrcab/row_compressed_row.csv", "r"); char l1[4096] = {0}, l2[4096] = {0};
        if (cf) { std::fgets(l1, sizeof l1, cf); std::fgets(l2, sizeof l2, cf); std::fclose(cf); }
        EXPECT(commas(l1) > 40 && commas(l1) == commas(l2), "aborted run: CSV header and row have the same number of columns");
    }
    // ---- union of row tails: n=4, widths 2,2. U row 0 has cols {2}, row 1 has cols {2,3}; L cols 0,1 both rows {2,3}. ----
    //  Ucols_S0 must be the union {2,3} (a code that used only the first row would get {2}). nnz(L+U) = 4+4 + 4 + 3 = 15.
    //  V = 16 (blocks col0 {0,1}, col1 {0,1}); V_row = (2+2+2)*2 + 2*2 = 16; V_row/nnz = 16/15.
    //  APPLY(S0->S1): vertical rows {2,3} -> diag rows of S1 = 1 segment; no horizontal arm. 1 APPLY, 1 segment.
    {
        std::set<std::pair<int, int>> e = dense_blocks({0, 2, 4}, {{0, 0}, {1, 1}});
        for (int c : {0, 1}) { e.insert({2, c}); e.insert({3, c}); }
        e.insert({0, 2}); e.insert({1, 2}); e.insert({1, 3});
        Example x({0, 2, 4}, e);
        meta.nnz_LU = x.nnz;
        auto r = hislu_row_compressed_stats(x.plan, x.sym, nullptr, meta);
        EXPECT(x.nnz == 15 && r.V == 16 && r.V_row == 16, "union example nnz 15, V 16, V_row 16 (needs the union of row tails)");
        EXPECT(r.applies == 1 && r.compressed.total == 1 && r.block.total == 1, "union example one APPLY, one segment");
        EXPECT(r.encE == 5 && r.arms == 1 && r.arms_B == 1, "union example mixed E: B 4 vs C 4 tie -> B, 4 + 1");
    }
    // ---- asymmetric structures: an arm exists only if its resident block exists (n=6, widths 2,2,2). ----
    //  (A) L(S1,S0) exists but U(S0,S1) does not. L: cols 0,1 rows {2,4}; cols 2,3 rows {4}. U: every row of S0..S1 has cols {4}.
    //   nnz(L+U) = 12 + 6 + 4 = 22; blocks: col0 {0,1,2}, col1 {1,2}, col2 {0,1,2} -> V = 12+8+12 = 32.
    //   Lrows: S0 {2,4}, S1 {4}; Ucols: S0 {4}, S1 {4}. V_row = (2+2+1)*2 + (2+1+1)*2 + 2*2 = 10+8+4 = 22.
    //   APPLY(S0->S1): no U(S0,S1) => no vertical arm; horizontal arm cols {4} -> position 0 of Ucols_S1 = 1 segment.
    //   APPLY(S0->S2): vertical rows {4} -> diag position 0 = 1. APPLY(S1->S2): vertical rows {4} = 1.
    //   => 3 APPLYs, 3 segments (row arm 2, col arm 1), all per-APPLY counts 1. Block storage: also 3.
    {
        std::set<std::pair<int, int>> e;
        for (int b = 0; b < 3; ++b) for (int r = 2 * b; r < 2 * b + 2; ++r) for (int c = 2 * b; c < 2 * b + 2; ++c) e.insert({r, c});
        for (int c : {0, 1}) { e.insert({2, c}); e.insert({4, c}); }
        for (int c : {2, 3}) e.insert({4, c});
        for (int r : {0, 1, 2, 3}) e.insert({r, 4});
        Example x({0, 2, 4, 6}, e);
        meta.nnz_LU = x.nnz;
        auto r = hislu_row_compressed_stats(x.plan, x.sym, nullptr, meta);
        EXPECT(x.nnz == 22 && r.V == 32 && r.V_row == 22, "asymmetric A: nnz 22, V 32, V_row 22");
        EXPECT(r.applies == 3 && r.unmapped == 0, "asymmetric A: three APPLYs");
        EXPECT(r.compressed.total == 3 && r.compressed.row_total == 2 && r.compressed.col_total == 1, "asymmetric A: no vertical arm without U(s,o)");
        EXPECT(r.block.total == 3 && r.compressed.max == 1 && near(r.compressed.mean, 1.0), "asymmetric A: block 3, all APPLYs have 1 segment");
        // segments: S0->S1 cols (0,0,1) (column 4 is index 0 of Ucols_S0); S0->S2 rows (3,0,1); S1->S2 rows (2,0,1): A = 24, B = 12, C = 3 entries = 6.
        // D = 16*3 + 4*((2+1) + (1+1)) = 68. E = 4*... padded S0: lrows 4, ucols 2 -> 8; S1: 2*2 = 4 -> E = 12; E_row = 2*1 + 1*1 = 3; MACs 8*2 + 4*2 = 24 vs 2*2 + 1*2 = 6.
        EXPECT(r.encA == 24 && r.encB == 12 && r.encC == 6 && r.encD == 68 && r.encD_tables == 20, "asymmetric A: encodings");
        EXPECT(r.encE == 9 && r.arms == 3 && r.arms_C == 3, "asymmetric A: mixed E, three arms of B 4 vs C 2 -> C 3 each");
        EXPECT(r.E == 12 && r.E_row == 3 && r.macs == 24 && r.macs_row == 6, "asymmetric A: E, E_row, update MACs");
    }
    //  (B) U(S0,S1) exists but L(S1,S0) does not. L: every column rows {4}. U: rows 0,1 cols {2,4}; rows 2,3 cols {4}.
    //   nnz(L+U) = 12 + 4 + 6 = 22; blocks: col0 {0,2}, col1 {0,1,2}, col2 {0,1,2} -> V = 8+12+12 = 32.
    //   Lrows: S0 {4}, S1 {4}; Ucols: S0 {2,4}, S1 {4}. V_row = (2+1+2)*2 + (2+1+1)*2 + 2*2 = 10+8+4 = 22.
    //   APPLY(S0->S1): vertical rows {4} -> position w+0 = 2 of S1's panel = 1 segment; no horizontal arm without L(S1,S0).
    //   APPLY(S0->S2): vertical rows {4} = 1.  APPLY(S1->S2): vertical rows {4} = 1.  => 3 APPLYs, 3 segments, all in the row arm.
    {
        std::set<std::pair<int, int>> e;
        for (int b = 0; b < 3; ++b) for (int r = 2 * b; r < 2 * b + 2; ++r) for (int c = 2 * b; c < 2 * b + 2; ++c) e.insert({r, c});
        for (int c : {0, 1, 2, 3}) e.insert({4, c});
        for (int r : {0, 1}) { e.insert({r, 2}); e.insert({r, 4}); }
        for (int r : {2, 3}) e.insert({r, 4});
        Example x({0, 2, 4, 6}, e);
        meta.nnz_LU = x.nnz;
        auto r = hislu_row_compressed_stats(x.plan, x.sym, nullptr, meta);
        EXPECT(x.nnz == 22 && r.V == 32 && r.V_row == 22, "asymmetric B: nnz 22, V 32, V_row 22");
        EXPECT(r.applies == 3 && r.unmapped == 0, "asymmetric B: three APPLYs");
        EXPECT(r.compressed.total == 3 && r.compressed.row_total == 3 && r.compressed.col_total == 0, "asymmetric B: no horizontal arm without L(o,s)");
        EXPECT(r.block.total == 3, "asymmetric B: block 3");
        EXPECT(r.encE == 9 && r.arms == 3 && r.arms_C == 3, "asymmetric B: mixed E, three arms of B 4 vs C 2 -> C 3 each");
    }
    // ---- chain: S0 updates only S1, S1 updates only S2 (n=6, widths 2,2,2); the active-set peak is at a later step. ----
    //  L: cols 0,1 rows {2,3}; cols 2,3 rows {4,5}. U: rows 0,1 cols {2,3}; rows 2,3 cols {4,5}. nnz = 12 + 8 + 8 = 28.
    //  Blocks: col0 {0,1}, col1 {0,1,2}, col2 {1,2} -> V = 8+12+8 = 28; V_row = 12+12+4 = 28 (full blocks).
    //  APPLY(S0->S1): rows {2,3} -> diagonal rows of S1: segment (2,0,2). APPLY(S1->S2): rows {4,5}: segment (2,0,2). 2 APPLYs, 2 segments.
    //  E = 2*2 + 2*2 = 8 = E_row; update MACs = 8 + 8 = 16.  A = 16, B = 8, C = 4 entries = 8, D = 16*2 + 4*(2+2 + 2+2) = 64 (tables 32).
    //  Active set: S1 resident on [0,1] with (2+2+2)*2 = 12 elements and 4 table entries; S2 on [1,2] with 4 elements, 0 entries.
    //  live: t0 12, t1 12+4 = 16, t2 4 -> peak 16 at step 1; tables at the peak 4 entries = 16 bytes (also the maximum).
    {
        std::set<std::pair<int, int>> e;
        for (int b = 0; b < 3; ++b) for (int r = 2 * b; r < 2 * b + 2; ++r) for (int c = 2 * b; c < 2 * b + 2; ++c) e.insert({r, c});
        for (int c : {0, 1}) { e.insert({2, c}); e.insert({3, c}); }
        for (int c : {2, 3}) { e.insert({4, c}); e.insert({5, c}); }
        for (int r : {0, 1}) { e.insert({r, 2}); e.insert({r, 3}); }
        for (int r : {2, 3}) { e.insert({r, 4}); e.insert({r, 5}); }
        Example x({0, 2, 4, 6}, e);
        meta.nnz_LU = x.nnz;
        auto r = hislu_row_compressed_stats(x.plan, x.sym, nullptr, meta);
        EXPECT(x.nnz == 28 && r.V == 28 && r.V_row == 28 && r.applies == 2 && r.compressed.total == 2 && r.unmapped == 0, "chain: sizes and segments");
        EXPECT(r.E == 8 && r.E_row == 8 && r.macs == 16 && r.macs_row == 16, "chain: E, E_row, update MACs");
        EXPECT(r.encA == 16 && r.encB == 8 && r.encC == 8 && r.encD == 64 && r.encD_tables == 32, "chain: encodings");
        EXPECT(r.encE == 10 && r.arms == 2 && r.arms_B == 2, "chain: mixed E, two arms with B 4 = C 4 -> B, 5 each");
        EXPECT(r.peak_row_elems == 16 && r.peak_row_step == 1 && r.tables_at_peak == 16 && r.tables_max == 16, "chain: active-set peak at step 1 and its tables");
    }
    // ---- mixed encoding E, the two cases of the Task 00d specification ----
    //  (1) source rows {5,9,12} into a target panel with rows {5,6,9,10,12,15}: n = 16, widths: S0 = col 0, fillers cols 1..4, the target
    //   supernode O = cols {5,6} (diagonal rows 5,6; Lrows {9,10,12,15}), fillers cols 7..15. Entries: diagonals; L(S0) rows {5,9,12};
    //   U(S0) cols {5,6}; L(O) rows {9,10,12,15} for both columns. nnz = 13 fillers + 1 + 4 + 3 + 2 + 8 = 31 = V_row.
    //   The only arm is APPLY(S0->O) vertical: rows 5, 9, 12 -> target positions 0 (diagonal), 2 + 0, 2 + 2 = 0, 2, 4: three segments of
    //   length 1 with source starts 1,2,3 (w0 + index): B = 3*4 = 12 bytes; C = 3 positions * 2 = 6 bytes -> C, 6 + 1 = 7 bytes.
    //   A = 24, D = 16 + 4*((3+2) + (4+0)) = 52.
    {
        std::vector<int> ptr{0, 1, 2, 3, 4, 5, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
        std::set<std::pair<int, int>> e;
        for (int b = 0; b + 1 < int(ptr.size()); ++b) for (int r = ptr[b]; r < ptr[b + 1]; ++r) for (int c = ptr[b]; c < ptr[b + 1]; ++c) e.insert({r, c});
        for (int r : {5, 9, 12}) e.insert({r, 0});
        for (int c : {5, 6}) e.insert({0, c});
        for (int c : {5, 6}) for (int r : {9, 10, 12, 15}) e.insert({r, c});
        Example x(ptr, e);
        meta.nnz_LU = x.nnz;
        auto r = hislu_row_compressed_stats(x.plan, x.sym, nullptr, meta);
        EXPECT(x.nnz == 31 && r.V_row == 31 && r.applies == 1 && r.unmapped == 0, "mixed E case 1: structure");
        EXPECT(r.compressed.total == 3 && r.encA == 24 && r.encB == 12 && r.encC == 6 && r.encD == 52, "mixed E case 1: segments A, B, C, D");
        EXPECT(r.encE == 7 && r.arms == 1 && r.arms_C == 1 && r.arms_B == 0, "mixed E case 1: C chosen, 6 + 1 bytes");
    }
    //  (2) 100 consecutive source rows into a target of 100 consecutive rows (n = 101, all supernodes of width 1): S0 = col 0 with
    //   L rows 1..100 and U(0,1); O = col 1 with L rows 2..100; fillers 2..100. Source rows 1..100 -> target positions 0 (diagonal),
    //   1 + 0..98 = 1..99: one segment (1, 0, 100): B = 4 bytes, C = 100*2 = 200 bytes -> B, 4 + 1 = 5 bytes. A = 8.
    //   nnz = 101 + 100 + 1 + 99 = 301 = V_row.
    {
        std::vector<int> ptr; for (int i = 0; i <= 101; ++i) ptr.push_back(i);
        std::set<std::pair<int, int>> e;
        for (int i = 0; i < 101; ++i) e.insert({i, i});
        for (int r = 1; r <= 100; ++r) e.insert({r, 0});
        e.insert({0, 1});
        for (int r = 2; r <= 100; ++r) e.insert({r, 1});
        Example x(ptr, e);
        meta.nnz_LU = x.nnz;
        auto r = hislu_row_compressed_stats(x.plan, x.sym, nullptr, meta);
        EXPECT(x.nnz == 301 && r.V_row == 301 && r.applies == 1 && r.unmapped == 0, "mixed E case 2: structure");
        EXPECT(r.compressed.total == 1 && r.encA == 8 && r.encB == 4 && r.encC == 200 && r.encC_entries == 100, "mixed E case 2: one segment, A, B, C");
        EXPECT(r.encE == 5 && r.arms == 1 && r.arms_B == 1 && r.arms_C == 0, "mixed E case 2: B chosen, 4 + 1 bytes");
    }
    std::printf("%d row-compressed checks passed\nALL ROW-COMPRESSED CHECKS PASSED\n", checks);
}
