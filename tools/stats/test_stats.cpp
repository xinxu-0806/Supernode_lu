// Self-test on the handoff's examples 2 (8x8) and 3 (9 variables), plus hand-derived
// expectations for the statistics added in TASK_00 step 3 (7x7 example of DESIGN_v0 section 5,
// and a width 1/4/1 case that separates the width buckets). Expected numbers are derived by hand
// in the comments, not by running the code.
#undef NDEBUG  // the checks below are asserts: they must never be compiled out
#include "fpga_plan_stats.h"
#include <cassert>
#include <sys/stat.h>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
static SupernodePlan make(std::vector<int> ptr, std::vector<std::vector<unsigned>> cols) {
    SupernodePlan p; p.ptr = ptr;
    for (size_t s = 0; s + 1 < ptr.size(); ++s) p.width.push_back(ptr[s+1]-ptr[s]);
    p.block_ptr.push_back(0); size_t off = 0;
    for (size_t s = 0; s < cols.size(); ++s) {
        for (unsigned r : cols[s]) { p.block_rows.push_back(r); p.offsets.push_back(off); off += p.width[r]*p.width[s]; }
        p.block_ptr.push_back(p.block_rows.size());
    }
    for (int w : p.width) { p.max_width = std::max(p.max_width, w); p.merged += w > 1; }
    return p;
}
static std::string read(const char* path) { std::ifstream f(path); std::stringstream b; b << f.rdbuf(); return b.str(); }
static int checks = 0;
static void has(const std::string& text, const std::string& want, const char* what) {
    ++checks;
    if (text.find(want) == std::string::npos) {
        std::printf("CHECK FAILED: %s\n  expected to find: %s\n", what, want.c_str());
        std::exit(1);
    }
}
int main() {
    for (const char* d : {"out2", "out3", "out4", "out7", "out3sn"}) mkdir(d, 0755);
    // Example 2: S0={0,1} S1={2} S2={3,4} S3={5,6,7}; offsets must be 0,4,10,11,15,19,25,31.
    auto p2 = make({0,2,3,5,8}, {{0,3},{1},{0,2,3},{2,3}});
    std::vector<size_t> want{0,4,10,11,15,19,25,31};
    assert(p2.offsets == want);
    hislu_fpga_stats(p2, {}, {}, "out2");
    std::string s2 = read("out2/summary.txt");
    std::printf("%s\n", s2.c_str());
    // Two updates: T32 (3,2,2)=12 MACs from S0, D3 (3,3,2)=18 MACs from S2 -> 30 MACs.
    assert(s2.find("update(block pairs)=2") != std::string::npos);
    assert(s2.find("update_MACs=30") != std::string::npos);
    assert(s2.find("padded_values=40") != std::string::npos);
    assert(s2.find("global levels (supernode DAG depth)=3") != std::string::npos);
    // Example 3: S0={a,b} S1={c,d} S2={e,f,g} S3={h} S4={i}; both updates write D2.
    auto p3 = make({0,2,4,7,8,9}, {{0,2},{1,2},{0,1,2},{3},{4}});
    std::vector<size_t> want3{0,4,10,14,20,26,32,41,42};
    assert(p3.offsets == want3);
    std::vector<Region> regions(3);
    regions[0] = {0,-1,1,2,0}; regions[1] = {1,0,-1,-1,1}; regions[2] = {2,0,-1,-1,1};
    std::vector<int> n2r{1,1,2,2,0,0,0,0,0};
    hislu_fpga_stats(p3, n2r, regions, "out3");
    std::string s3 = read("out3/summary.txt"), csv3 = read("out3/supernodes.csv");
    std::printf("%s\n%s\n%s\n", s3.c_str(), csv3.c_str(), read("out3/regions.csv").c_str());
    assert(s3.find("update_MACs=36") != std::string::npos);
    assert(csv3.find("\n2,4,3,0,1,0,0,0,0,") != std::string::npos);  // S2: level 1, region 0
    assert(s3.find("  2\t2\t3\t0") != std::string::npos);            // hottest owner S2 has fan-in 2

    // ---- Additional statistics. ----
    // Example 2 (widths 2,1,2,3; blocks: col0 {0,3}, col1 {1}, col2 {0,2,3}, col3 {2,3}).
    //  E = S0: lrows 3 * ucols 2 = 6, S2: 3 * 3 = 9  -> 15. V = 40.
    //  L-shape sizes: S0 (5*2 col + 2*2 row)=14, S1 1, S2 (5*2 + 2*3)=16, S3 9; sum 40 = V.
    //  owners: S0 -> {2}, S2 -> {3}; first_update = {0,1,0,2}; only updated owners count: S2 [0,2], S3 [2,3]
    //  live: t0 16, t1 16, t2 16+9=25, t3 9 -> peak 25 elements = 100 bytes at step 2.
    //  debug (also the never-updated L-shape being factored): t0 16+14=30, t1 16+1=17, t2 25, t3 9 -> 30 at step 0.
    //  pad_ratio = V/nnz_LU = 40/36 = 1.111111, pad_fraction = 4/40 = 0.1.
    //  widths sorted 1,2,2,3 -> lower median 2; width-1 fraction 0.25. Both update sources have w=2 -> update share of bucket 2-3 = 100%.
    //  all-work: S0 diag 5 + panel 12+4 + update 12 = 33, S1 1, S2 5 + 12+6 + 18 = 41, S3 diag 16 -> 91;
    //   bucket 1: 1/91 = 0.010989, bucket 2-3 (S0,S2,S3): 90/91 = 0.989011; last 1% = S3: 16/91 = 0.175824.
    {
        FpgaStatsMeta m; m.matrix = "ex2"; m.width = 3; m.nnz_A = 0; m.nnz_LU = 36;
        hislu_fpga_stats(p2, {}, {}, "out2", m);
        std::string s = read("out2/summary.txt");
        has(s, "E=15 V=40 E/V=0.375000", "ex2 E and E/V");
        has(s, "pad_ratio=1.111111 pad_fraction=0.100000", "ex2 pad ratio 40/36");
        has(s, "largest_L_shape: supernode=2 elements=16 FP32=0.062500 KiB", "ex2 largest L-shape");
        has(s, "single_cluster_active_peak: elements=25 FP32=0.000095 MiB at_step=2", "ex2 active-set peak");
        has(s, "debug_peak_with_transient_factor_buffer: elements=30 FP32=0.000114 MiB at_step=0", "ex2 transient peak");
        has(s, "width_median=2 width1_fraction=0.250000", "ex2 width summary");
        has(s, "  w=2-3\t1.000000\t0.989011", "ex2 width bucket 2-3");
        has(s, "  w=1\t0.000000\t0.010989", "ex2 width bucket 1");
        has(s, "  last_1pct(1 supernodes)\tupdate_MACs=0.000000\tall_work=0.175824", "ex2 tail 1%");
        has(s, "basis=tail", "ex2 no ND regions -> tail basis");
        std::string row = read("out2/summary_row.csv");
        has(row, "matrix,ordering,W,note,n,nnz_A,supernodes,", "summary_row header");
        has(row, "\nex2,-,3,-,8,0,4,0.250000,2,40,", "summary_row values");
    }
    // Extra case (an earlier reading of the 7x7 example): three supernodes of widths 2,2,3 (the document's
    // S0,S2,S3) with every block present: S0 col {D0,L20,L30}, S2 col {U02,D2,L32}, S3 col {U03,U23,D3}.
    //  V = 49. update pairs: S0 2x2=4, S2 1x1=1 -> 5. MACs: S0 lrows 5 * ucols 5 * w2 = 50, S2 3*3*2 = 18 -> 68.
    //  E = 5*5 + 3*3 = 34, E/V = 34/49 = 0.693878.
    //  L-shapes: S0 (2+2+3)*2 + 2*(2+3) = 24, S2 (2+3)*2 + 2*3 = 16, S3 9; sum 49.
    //  owners: S0 -> {1,2}, S1 -> {2}; updated owners S1 [0,1] = 16, S2 [0,2] = 9 -> peak 25 at step 0
    //  (debug with the never-updated S0 buffer being factored at step 0: 24+16+9 = 49).
    //  max L-shape 24 elements = 96 bytes = 0.093750 KiB at supernode 0.
    {
        auto p7 = make({0,2,4,7}, {{0,1,2},{0,1,2},{0,1,2}});
        FpgaStatsMeta m; m.matrix = "ex3sn"; m.width = 3; m.nnz_A = 49; m.nnz_LU = 49;
        hislu_fpga_stats(p7, {}, {}, "out3sn", m);
        std::string s = read("out3sn/summary.txt");
        has(s, "update(block pairs)=5", "3-supernode update block pairs");
        has(s, "update_MACs=68", "3-supernode update MACs");
        has(s, "E=34 V=49 E/V=0.693878", "3-supernode E and E/V");
        has(s, "pad_ratio=1.000000 pad_fraction=0.000000", "3-supernode pad ratio");
        has(s, "largest_L_shape: supernode=0 elements=24 FP32=0.093750 KiB", "3-supernode largest L-shape");
        has(s, "single_cluster_active_peak: elements=25 FP32=0.000095 MiB at_step=0", "3-supernode active-set peak");
        has(s, "debug_peak_with_transient_factor_buffer: elements=49 FP32=0.000187 MiB at_step=0", "3-supernode transient peak");
        has(s, "width_median=2 width1_fraction=0.000000", "3-supernode width summary");
        has(s, "factors_fit_8GiB=1", "3-supernode fits in 8 GiB");
    }
    // Example 3 with its ND regions (region 0 is the root separator with children 1,2; S0 in region 1, S1 in 2).
    //  E = 3*3 + 3*3 = 18. L-shapes: S0 16, S1 16, S2 9, S3 1, S4 1 (sum 43 = V).
    //  owners: S0 -> {2}, S1 -> {2}; only S2 is updated (first_update 0): live t0..t2 = 9 -> peak 9 elements at step 0.
    //  debug (never-updated buffer being factored): t0 9+16=25, t1 9+16=25 -> 25 at step 0.
    //  all-work per supernode (diag w+w(w-1)/2+w(w-1)(2w-1)/3, panel lrows*w^2+ucols*w(w-1), update MACs):
    //   S0 5+18+18=41, S1 41, S2 16 (w=3: 3+3+10), S3 1, S4 1 -> total 100.
    //  Separator supernodes (region 0) = S2,S3,S4: update MACs 0/36 = 0, all-work 18/100 = 0.18.
    //  Literal "all regions with depth<=1": regions 0,1,2 = everything = 1.0.
    //  count=5 -> last 1% and last 5% are both 1 supernode (S4): update 0, all-work 1/100 = 0.01.
    {
        FpgaStatsMeta m; m.matrix = "ex3"; m.width = 3;
        hislu_fpga_stats(p3, n2r, regions, "out3", m);
        std::string s = read("out3/summary.txt");
        has(s, "E=18 V=43 E/V=0.418605", "ex3 E and E/V");
        has(s, "pad_ratio=n/a", "ex3 pad ratio unknown");
        has(s, "largest_L_shape: supernode=0 elements=16", "ex3 largest L-shape");
        has(s, "single_cluster_active_peak: elements=9 FP32=0.000034 MiB at_step=0", "ex3 active-set peak");
        has(s, "debug_peak_with_transient_factor_buffer: elements=25 FP32=0.000095 MiB at_step=0", "ex3 transient peak");
        has(s, "basis=nd", "ex3 ND basis");
        has(s, "  nd_separators_depth<=1\tupdate_MACs=0.000000\tall_work=0.180000", "ex3 separator share");
        has(s, "  debug_nd_all_regions_depth<=1(literal)\tupdate_MACs=1.000000\tall_work=1.000000", "ex3 literal share");
        has(s, "  last_1pct(1 supernodes)\tupdate_MACs=0.000000\tall_work=0.010000", "ex3 tail 1%");
        has(s, "  last_5pct(1 supernodes)\tupdate_MACs=0.000000\tall_work=0.010000", "ex3 tail 5%");
    }
    // Widths 1,4,1; blocks col0 {0,1}, col1 {0,1,2}, col2 {1,2}. V = 1+4+4+16+4+4+1 = 34.
    //  S0: lrows 4, ucols 4, w1 -> 16 MACs (bucket 1). S1: lrows 1, ucols 1, w4 -> 4 MACs (bucket 4-7). S2: none.
    //  update shares: w=1 16/20 = 0.8, w=4-7 4/20 = 0.2. E = 16 + 1 = 17, E/V = 0.5.
    //  all-work: S0 diag 1 + panel 4*1 + update 16 = 21; S1 diag 38 (4+6+28) + panel 16+12 + update 4 = 70; S2 1;
    //   total 92 -> w=1: 22/92 = 0.239130, w=4-7: 70/92 = 0.760870.
    //  L-shapes: S0 (1+4)*1 + 1*4 = 9; S1 (4+1)*4 + 4*1 = 24; S2 1 -> max 24 at supernode 1.
    //  owners: S0 -> {1}, S1 -> {2}; updated owners S1 [0,1] = 24, S2 [1,2] = 1 -> live t0 24, t1 25, t2 1 -> peak 25 at step 1.
    //  debug (never-updated S0 buffer at step 0): 24+9 = 33 at step 0.
    //  count=3 -> last 1%/5% = S2: update 0, all-work 1/92 = 0.010870.
    {
        auto p4 = make({0,1,5,6}, {{0,1},{0,1,2},{1,2}});
        FpgaStatsMeta m; m.matrix = "ex4"; m.width = 4;
        hislu_fpga_stats(p4, {}, {}, "out4", m);
        std::string s = read("out4/summary.txt");
        has(s, "update_MACs=20", "ex4 update MACs");
        has(s, "E=17 V=34 E/V=0.500000", "ex4 E and E/V");
        has(s, "  w=1\t0.800000\t0.239130", "ex4 bucket w=1");
        has(s, "  w=4-7\t0.200000\t0.760870", "ex4 bucket w=4-7");
        has(s, "  w=2-3\t0.000000\t0.000000", "ex4 empty bucket");
        has(s, "largest_L_shape: supernode=1 elements=24 FP32=0.093750 KiB", "ex4 largest L-shape");
        has(s, "single_cluster_active_peak: elements=25 FP32=0.000095 MiB at_step=1", "ex4 active-set peak");
        has(s, "debug_peak_with_transient_factor_buffer: elements=33 FP32=0.000126 MiB at_step=0", "ex4 transient peak");
        has(s, "  last_1pct(1 supernodes)\tupdate_MACs=0.000000\tall_work=0.010870", "ex4 tail 1%");
    }

    // DESIGN_v0 section 5 7x7 example (corrected): widths 2,1,2,2, n=7.
    //  block columns: S0 {0,2,3}, S1 {1,2}, S2 {0,1,2,3}, S3 {0,2,3}. Values per column: (2+2+2)*2=12, (1+2)*1=3,
    //  (2+1+2+2)*2=14, (2+2+2)*2=12 -> V = 41.
    //  update pairs: S0 L{2,3} x U{2,3} = 4, S1 L{2} x U{2} = 1, S2 L{3} x U{3} = 1 -> 6.
    //  E = 4*4 + 2*2 + 2*2 = 24, E/V = 24/41 = 0.585366. MACs: 4*4*2 = 32, 2*2*1 = 4, 2*2*2 = 8 -> 44.
    //  owners: S0 -> {2,3}, S1 -> {2}, S2 -> {3}; fan-in S2 = 2 (from S0,S1), S3 = 2 (from S0,S2); first_update = {0,1,0,0}.
    //  L-shapes: S0 12+8 = 20, S1 3+2 = 5, S2 8+4 = 12, S3 4 (sum 41). Updated owners S2 [0,2] = 12, S3 [0,3] = 4
    //  -> live 16 at steps 0..2 -> peak 16 (S2's 12 + S3's 4) at step 0. Debug with S0's buffer: 20+12+4 = 36.
    //  nnz_LU is set to 34 here only to exercise pad_ratio = 41/34 = 1.205882, pad_fraction = 7/41 = 0.170732.
    //  all-work: S0 diag 5 + panel 4*4+4*2=24 + 32 = 61; S1 diag 1 + panel 2*1=2 + 4 = 7; S2 5 + (2*4+2*2=12) + 8 = 25;
    //  S3 diag 5 -> total 98. Width buckets: update w=1 4/44 = 0.090909, w=2-3 40/44 = 0.909091;
    //  all-work w=1 7/98 = 0.071429, w=2-3 91/98 = 0.928571. Last 1%/5% = S3: update 0, all-work 5/98 = 0.051020.
    {
        auto p7 = make({0,2,3,5,7}, {{0,2,3},{1,2},{0,1,2,3},{0,2,3}});
        FpgaStatsMeta m; m.matrix = "ex7"; m.width = 2; m.nnz_A = 0; m.nnz_LU = 34;
        hislu_fpga_stats(p7, {}, {}, "out7", m);
        std::string s = read("out7/summary.txt"), csv = read("out7/supernodes.csv");
        has(s, "n=7 supernodes=4 merged=3 max_width=2 blocks=12", "7x7 header");
        has(s, "padded_values=41", "7x7 V");
        has(s, "update(block pairs)=6", "7x7 update block pairs");
        has(s, "update_MACs=44", "7x7 update MACs");
        has(s, "E=24 V=41 E/V=0.585366", "7x7 E and E/V");
        has(s, "pad_ratio=1.205882 pad_fraction=0.170732", "7x7 pad ratio");
        has(s, "total_update_MACs=44 total_all_work=98", "7x7 totals");
        has(s, "largest_L_shape: supernode=0 elements=20 FP32=0.078125 KiB", "7x7 largest L-shape");
        has(s, "single_cluster_active_peak: elements=16 FP32=0.000061 MiB at_step=0", "7x7 active-set peak");
        has(s, "debug_peak_with_transient_factor_buffer: elements=36 FP32=0.000137 MiB at_step=0", "7x7 transient peak");
        has(s, "  3\t2\t2\t0\n  2\t2\t2\t0\n", "7x7 fan-in S2=2, S3=2 (hottest owners)");
        has(csv, "\n2,3,2,0,1,1,1,2,2,5,12,8,2,1,", "7x7 S2 row: fan-in 2, MACs 8");
        has(csv, "\n3,5,2,0,2,0,0,0,0,5,0,0,2,0,", "7x7 S3 row: fan-in 2");
        has(s, "  w=1\t0.090909\t0.071429", "7x7 bucket w=1");
        has(s, "  w=2-3\t0.909091\t0.928571", "7x7 bucket w=2-3");
        has(s, "  last_1pct(1 supernodes)\tupdate_MACs=0.000000\tall_work=0.051020", "7x7 tail 1%");
    }
    std::printf("%d additional checks passed\n", checks);
    std::puts("ALL CHECKS PASSED");
}
