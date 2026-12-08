// Self-test of the golden: primitives, adder tree, diagonal unit, the array engine (AVX-512 == scalar), and whole-matrix execution of hand-derived examples
// (SPEC 13 2x2, 5x5, 7x7, packed BTF, PIVCHK unit segments, ISA_v0.1 ring and source buffer). Inputs are built from KNOWN factors L and U with exactly representable
// entries, so the expected result image is the layout of L\U written down independently of the planner and of the golden.
#undef NDEBUG
#include "../planner/test_common.h"
#include "fp_prims.h"
#include "golden.h"
#include <cmath>
#include <cstring>

int g_checks = 0;
using namespace isa;
using std::vector;
static uint32_t B(float x) { return fp::bits(x); }
static float F(uint32_t b) { return fp::from_bits(b); }

// ---- an independent adder tree: recursive halving over 16 leaves (same pairing as SPEC 4.1: ((p0+p1)+(p2+p3))+((p4+p5)+(p6+p7)) ... ) ----
static float tree_rec(const float* p, int n) { return n == 1 ? p[0] : fp::add(tree_rec(p, n / 2), tree_rec(p + n / 2, n / 2)); }

struct Layout { uint32_t first, w; vector<uint32_t> R, C; };   // independent description of one shape (global indices)

// result image of known factors: F[i][j] = L\U entry (L strictly below the diagonal, U on and above it)
static vector<uint8_t> expected_image(const vector<Layout>& sh, const vector<vector<double>>& Fm, size_t total_bytes) {
    vector<uint8_t> img(total_bytes, 0); size_t base = 0;
    for (const Layout& s : sh) {
        const size_t nvec = s.w + s.R.size() + s.C.size();
        auto put = [&](size_t v, size_t e, double x) { float f = float(x); std::memcpy(&img[base + (v * s.w + e) * 4], &f, 4); };
        for (uint32_t i = 0; i < s.w; ++i) for (uint32_t j = 0; j < s.w; ++j) put(i, j, Fm[s.first + i][s.first + j]);
        for (size_t t = 0; t < s.R.size(); ++t) for (uint32_t j = 0; j < s.w; ++j) put(s.w + t, j, Fm[s.R[t]][s.first + j]);
        for (size_t u = 0; u < s.C.size(); ++u) for (uint32_t i = 0; i < s.w; ++i) put(s.w + s.R.size() + u, i, Fm[s.first + i][s.C[u]]);
        base += (nvec * s.w * 4 + 63) / 64 * 64;
    }
    return img;
}
// dense factors: l below the diagonal, u on/above; M = (I + l) * u (exact in double)
static vector<vector<double>> dense_M(const vector<vector<double>>& Fm) {
    const int n = Fm.size(); vector<vector<double>> M(n, vector<double>(n, 0.0));
    for (int i = 0; i < n; ++i) for (int j = 0; j < n; ++j) for (int k = 0; k <= std::min(i, j); ++k) M[i][j] += (k == i ? 1.0 : Fm[i][k]) * (k <= j ? Fm[k][j] : 0.0);
    return M;
}
// runs planner + golden (both engines, both schedules) and compares the image bit for bit with the expectation
static void run_example(const char* name, const vector<int>& ptr, const std::set<std::pair<int, int>>& pattern, const vector<vector<double>>& Fm, const vector<Layout>& layout, const vector<uint32_t>& btf, bool expect_pack,
                        PlanArtifacts* art_out = nullptr, golden::Result* res_out = nullptr) {
    Example x(ptr, pattern); const auto M = dense_M(Fm);
    vector<Entry> ent; for (auto e : pattern) ent.push_back({uint32_t(e.first), uint32_t(e.second), float(M[e.first][e.second])});
    PlanInput in; in.n = ptr.back(); in.sym = &x.sym; in.plan = &x.plan; in.entries = &ent; in.btf_bounds = btf;
    PlanOptions po; po.order_mode = 0; po.merge_alpha = -1; PlanArtifacts art; PlanReport r = run_planner(in, po, &art);
    if (!(r.static_ok && r.pool_fit)) std::printf("%s: static_ok %d pool_fit %d %s\n", name, (int)r.static_ok, (int)r.pool_fit, r.static_first_message.c_str());
    EXPECT(r.static_ok && r.pool_fit, name);
    (void)expect_pack;
    const vector<uint8_t> want = expected_image(layout, Fm, art.fact.size());
    EXPECT(want.size() == art.fact.size(), name);
    for (int engine = 0; engine < 2; ++engine) for (int sched = 0; sched < 3; ++sched) {
        golden::Options o; o.scalar = engine == 1; o.schedule = sched;
        golden::Result g = golden::run(art.memq.data(), art.memq.size(), art.compq.data(), art.compq.size(), art.diagq.data(), art.diagq.size(), art.fact.data(), art.fact.size(), o);
        if (!g.ok) std::printf("%s: golden error: %s\n", name, g.error.c_str());
        if (g.ok && !(g.pivots.empty() && g.nonfinite == 0)) std::printf("%s: pivots %zu nonfinite %llu\n", name, g.pivots.size(), (unsigned long long)g.nonfinite);
        EXPECT(g.ok && g.pivots.empty() && g.nonfinite == 0 && g.ld == r.final_ld && g.st == r.final_st && g.cp == r.final_cp && g.dg == r.final_dg && g.sr == r.final_sr, name);
        EXPECT(g.diags == r.diags && g.trsms == r.diags && g.srcbuf_groups == r.groups, "every shape is small: every APPLY_GROUP reads the source buffer");
        EXPECT(g.status == 1, "status: only the done bit");
        if (g.image != want) {
            for (size_t b = 0; b < want.size(); b += 4) if (std::memcmp(&g.image[b], &want[b], 4)) { float a, c; std::memcpy(&a, &g.image[b], 4); std::memcpy(&c, &want[b], 4); std::printf("%s: first difference at byte %zu: got %.9g want %.9g\n", name, b, a, c); break; }
        }
        EXPECT(g.image == want, name);
        if (art_out && engine == 0 && sched == 0) { *art_out = art; if (res_out) *res_out = g; }
    }
}

int main() {
    golden::set_ftz_daz();
    // ============ primitives, by hand ============
    EXPECT(B(fp::add(1.0f, 2.0f)) == B(3.0f) && B(fp::sub(1.0f, 1.0f)) == B(0.0f) && B(fp::sub(-0.0f, 0.0f)) == B(-0.0f), "add/sub basics, -0 - +0 = -0");
    EXPECT(B(fp::sub(-0.0f, -0.0f)) == B(0.0f) && B(fp::add(-0.0f, 0.0f)) == B(0.0f) && B(fp::mul(0.0f, -1.0f)) == B(-0.0f), "signs of zero: (-0)-(-0) = +0, (-0)+(+0) = +0, +0*-1 = -0");
    EXPECT(B(fp::mul(F(0x00000001), 1.0f)) == B(0.0f) && B(fp::mul(F(0x80000001), 1.0f)) == B(-0.0f), "DAZ keeps the sign: subnormal * 1 = +-0");
    EXPECT(B(fp::mul(F(0x00800000), 0.5f)) == B(0.0f) && B(fp::mul(F(0x80800000), 0.5f)) == B(-0.0f), "FTZ keeps the sign: smallest normal * 0.5 = +-0");
    EXPECT(B(fp::div(1.0f, 4.0f)) == B(0.25f) && B(fp::div(1.0f, 3.0f)) == 0x3EAAAAABu, "1/4 exact, 1/3 rounded to nearest even (0x3EAAAAAB)");
    EXPECT(B(fp::div(0.0f, 0.0f)) == 0x7FC00000u && B(fp::add(F(0x7F800000), F(0xFF800000))) == 0x7FC00000u, "NaN results are the canonical 0x7FC00000");
    EXPECT(B(fp::add(16777216.0f, 1.0f)) == B(16777216.0f) && B(fp::add(16777218.0f, 1.0f)) == B(16777220.0f), "round to nearest even: 2^24+1 -> 2^24, 2^24+2+1 -> 2^24+4");
    // ============ adder tree order ============
    {   // vector A: p0 = 2^24, p1 = p2 = p3 = 1: the specified tree gives (2^24+1)+(1+1) = 2^24 + 2 = 16777218; a sequential sum gives 2^24
        float p[16] = {16777216.0f, 1, 1, 1}; EXPECT(B(fp::tree16(p)) == B(16777218.0f), "tree vector A: 16777218 (a sequential sum would give 16777216)");
        // vector B: p0 = 2^24, p8 = p9 = 1 (rest 0): adjacent pairing gives 2^24 + 2; pairing p_k with p_{k+8} first gives 2^24 + 1 -> 2^24 at the top
        float q[16] = {16777216.0f}; q[8] = 1; q[9] = 1; EXPECT(B(fp::tree16(q)) == B(16777218.0f), "tree vector B: 16777218 (stride-8 pairing would give 16777216)");
        // vector C: p0 = 2^24, p4 = p5 = 1: ((p0+p1)+(p2+p3)) = 2^24, ((p4+p5)+(p6+p7)) = 2: the sum at the second level is 2^24 + 2 = 16777218
        float r[16] = {16777216.0f}; r[4] = 1; r[5] = 1; EXPECT(B(fp::tree16(r)) == B(16777218.0f), "tree vector C");
        // vector D: p0 = 2^24, p2 = 1, p4 = 1: (2^24 + 0) + (1 + 0) = 2^24 + 1 -> 2^24 at level 2; then + (1 + 0): 2^24 + 1 -> 2^24. a pairing (p0+p4) first would keep 2^24 too; separates only with vector E
        float s[16] = {16777216.0f}; s[2] = 1; s[3] = 1; s[4] = 1; s[5] = 1; EXPECT(B(fp::tree16(s)) == B(16777220.0f), "tree vector E: (2^24+0) + (2) at level 2 = 2^24+2, + (2) at level 3 = 2^24+4");
        std::srand(7);
        for (int it = 0; it < 200000; ++it) {          // against an independently written recursive tree
            float v[16]; for (int k = 0; k < 16; ++k) { uint32_t b = (uint32_t(std::rand()) << 16) ^ uint32_t(std::rand()); if (it % 3 == 0) b = (b & 0x807FFFFF) | ((std::rand() % 4) << 23); if (((b >> 23) & 255) == 255) b &= 0xBFFFFFFF; v[k] = F(b); }
            EXPECT(B(fp::tree16(v)) == B(tree_rec(v, 16)), "tree16 equals the recursive tree");
        }
    }
    // ============ array engine: AVX-512 equals the scalar primitives bit for bit ============
    {
        std::srand(11); long bad = 0;
        for (int it = 0; it < 20000; ++it) {
            alignas(64) float m[16][16]; alignas(64) float in[16]; alignas(64) float a[16], b[16];
            const int rows = 1 + std::rand() % 16, w = 1 + std::rand() % 16;
            auto rnd = [&]() { uint32_t b2 = (uint32_t(std::rand()) << 16) ^ uint32_t(std::rand()); switch (std::rand() % 5) { case 0: b2 &= 0x807FFFFF; break; case 1: b2 = (b2 & 0x80FFFFFF) | (uint32_t(120 + std::rand() % 10) << 23); break; case 2: b2 = (b2 & 0x80000000); break; default: b2 = (b2 & 0x8000FFFF) | (uint32_t(100 + std::rand() % 50) << 23); } return F(b2); };
            for (auto& row : m) for (float& v : row) v = rnd();
            for (float& v : in) v = rnd();
            golden::array_scalar(m, rows, w, in, a); golden::array_avx(m, rows, w, in, b);
            for (int x = 0; x < rows; ++x) if (B(a[x]) != B(b[x])) ++bad;
        }
        EXPECT(bad == 0, "AVX-512 array engine bit-identical to the scalar primitives (20000 random 16x16 problems incl. subnormals, zeros of both signs)");
    }
    // ============ diagonal unit: D = [[4,2],[2,3]] (SPEC 13) ============
    {
        golden::Dense d, li, ui; std::memset(&d, 0, sizeof d); d.a[0][0] = 4; d.a[0][1] = 2; d.a[1][0] = 2; d.a[1][1] = 3;
        golden::Options o; vector<golden::ZeroPivot> piv; uint64_t nf = 0; golden::diag_unit(d, 2, 0, o, li, ui, piv, nf);
        EXPECT(d.a[0][0] == 4 && d.a[0][1] == 2 && d.a[1][0] == 0.5f && d.a[1][1] == 2, "LU of [[4,2],[2,3]] = L\\U [[4,2],[0.5,2]]");
        EXPECT(ui.a[0][0] == 0.25f && ui.a[0][1] == -0.25f && ui.a[1][0] == 0 && ui.a[1][1] == 0.5f, "U^-1 = [[0.25,-0.25],[0,0.5]]");
        EXPECT(li.a[0][0] == 1 && li.a[0][1] == 0 && li.a[1][0] == -0.5f && li.a[1][1] == 1, "L^-1 = [[1,0],[-0.5,1]]");
        EXPECT(piv.empty() && nf == 0, "no zero pivot");
        golden::Dense z; std::memset(&z, 0, sizeof z); z.a[0][0] = 0.0f; z.a[0][1] = 1; z.a[1][0] = 1; z.a[1][1] = 1;   // zero pivot: replaced by +floor
        golden::Dense l2, u2; vector<golden::ZeroPivot> p2; nf = 0; golden::diag_unit(z, 2, 10, o, l2, u2, p2, nf);
        EXPECT(p2.size() == 1 && p2[0].column == 10 && p2[0].kind == 1 && z.a[0][0] == 1e-13f, "exact zero pivot replaced by +1e-13 and recorded with its global column");
        golden::Dense z2; std::memset(&z2, 0, sizeof z2); z2.a[0][0] = F(0x80000000u); z2.a[0][1] = 1; z2.a[1][0] = 1; z2.a[1][1] = 1; p2.clear();
        golden::diag_unit(z2, 2, 0, o, l2, u2, p2, nf); EXPECT(p2.size() == 1 && z2.a[0][0] == -1e-13f, "-0 pivot replaced by -floor (copysign)");
        golden::Dense z3; std::memset(&z3, 0, sizeof z3); z3.a[0][0] = F(0x00000007u); z3.a[1][1] = 1; p2.clear();
        golden::diag_unit(z3, 2, 0, o, l2, u2, p2, nf); EXPECT(p2.size() == 1, "a subnormal pivot counts as zero (DAZ) in the default mode");
        golden::Dense z4; std::memset(&z4, 0, sizeof z4); z4.a[0][0] = 1e-20f; z4.a[1][1] = 1; p2.clear();
        golden::diag_unit(z4, 2, 0, o, l2, u2, p2, nf); EXPECT(p2.empty() && z4.a[0][0] == 1e-20f, "default mode: a tiny non-zero pivot is kept");
        golden::Options o2; o2.pivot_threshold = true; golden::Dense z5; std::memset(&z5, 0, sizeof z5); z5.a[0][0] = 1e-20f; z5.a[1][1] = 1; p2.clear();
        golden::diag_unit(z5, 2, 0, o2, l2, u2, p2, nf); EXPECT(p2.size() == 1 && z5.a[0][0] == 1e-13f, "threshold mode: |p| < floor replaced");
        golden::Dense z6; std::memset(&z6, 0, sizeof z6); z6.a[0][0] = F(0x7F800000u); z6.a[1][1] = 1; p2.clear(); nf = 0;
        golden::diag_unit(z6, 2, 3, o, l2, u2, p2, nf); EXPECT(p2.size() == 1 && p2[0].kind == 2 && p2[0].column == 3 && nf > 0, "an infinite pivot is recorded as non-finite (kind 2) and not replaced");
    }
    // ============ SPEC 13 2x2 example inside a 3x3 matrix: D = [[4,2],[2,3]], row 2 left [8,6], column 2 above [4,5], corner 100 ============
    //  expected: D -> L\U [[4,2],[0.5,2]]; L row (row 2) = [8,6] Uinv = [2,1]; U column (col 2) = Linv [4,5] = [4,3]; corner 100 - (2*4 + 1*3) = 89.
    {
        vector<int> ptr{0, 2, 3};
        auto pattern = dense_blocks(ptr, {{0,0},{1,0},{0,1},{1,1}});
        Example x(ptr, pattern);
        double Mv[3][3] = {{4, 2, 4}, {2, 3, 5}, {8, 6, 100}};
        vector<Entry> ent; for (auto e : pattern) ent.push_back({uint32_t(e.first), uint32_t(e.second), float(Mv[e.first][e.second])});
        PlanInput in; in.n = 3; in.sym = &x.sym; in.plan = &x.plan; in.entries = &ent;
        PlanOptions po; po.order_mode = 0; po.merge_alpha = -1; po.pack_btf = false;   // the whole 3x3 matrix is one BTF block of size <= 4: do not pack it, the example is about the panel solves
        PlanArtifacts art; PlanReport r = run_planner(in, po, &art);
        EXPECT(r.static_ok && art.fact.size() == 128, "2x2 plan");
        // S0: w2, R={2}, C={2}: 4 vectors = 32 bytes -> 1 unit; S1: 1 vector w1 -> 1 unit
        float init[24]; std::memcpy(init, art.fact.data(), sizeof init);
        EXPECT(init[0] == 4 && init[1] == 2 && init[2] == 2 && init[3] == 3 && init[4] == 8 && init[5] == 6 && init[6] == 4 && init[7] == 5 && init[16] == 100, "2x2 FACT image before: D rows, L row [8,6], U column [4,5], S1 [100]");
        for (int engine = 0; engine < 2; ++engine) for (int sched = 0; sched < 3; ++sched) {
            golden::Options o; o.scalar = engine; o.schedule = sched;
            golden::Result g = golden::run(art.memq.data(), art.memq.size(), art.compq.data(), art.compq.size(), art.diagq.data(), art.diagq.size(), art.fact.data(), art.fact.size(), o);
            EXPECT(g.ok && g.status == 1, "2x2 golden runs");
            float out[32]; std::memcpy(out, g.image.data(), sizeof out);
            const float want[8] = {4, 2, 0.5f, 2, 2, 1, 4, 3};
            EXPECT(std::memcmp(out, want, sizeof want) == 0, "2x2 result S0: [[4,2],[0.5,2]], L row [2,1], U column [4,3]");
            EXPECT(out[16] == 89.0f, "2x2 result S1: 100 - (2*4 + 1*3) = 89 (then DIAG of a 1x1 block keeps 89)");
            EXPECT(g.array_beats == 1 + 1 + 1, "2x2 array beats: L row, U column, one streamed vector of the vertical arm");
            // the substitution variant gives the same numbers here (exact arithmetic)
            golden::Options os = o; os.substitution = true; golden::Result gs = golden::run(art.memq.data(), art.memq.size(), art.compq.data(), art.compq.size(), art.diagq.data(), art.diagq.size(), art.fact.data(), art.fact.size(), os);
            EXPECT(gs.ok && gs.image == g.image, "2x2 substitution variant agrees on exact data");
        }
    }
    // ============ dense known factors: 5x5 (widths 2,3), 7x7 (widths 2,1,2,2) ============
    auto make_F = [](int n) {
        vector<vector<double>> Fm(n, vector<double>(n, 0.0));
        const double dg[12] = {2, 4, 1, 2, 4, 1, 2, 4, 1, 2, 4, 1};
        for (int i = 0; i < n; ++i) for (int j = 0; j < n; ++j) {
            if (i > j) Fm[i][j] = ((i * 3 + j * 5) % 4 == 0 ? 0.5 : (i * 3 + j * 5) % 4 == 1 ? -0.25 : (i * 3 + j * 5) % 4 == 2 ? 0.25 : -0.5);
            else if (i < j) Fm[i][j] = ((i * 7 + j * 3) % 4 == 0 ? 1.0 : (i * 7 + j * 3) % 4 == 1 ? -0.5 : (i * 7 + j * 3) % 4 == 2 ? 0.5 : -1.0);
            else Fm[i][j] = dg[i];
        }
        return Fm;
    };
    {   // 5x5
        vector<int> ptr{0, 2, 5}; auto pat = dense_blocks(ptr, {{0,0},{1,0},{0,1},{1,1}});
        vector<Layout> lay = {{0, 2, {2, 3, 4}, {2, 3, 4}}, {2, 3, {}, {}}};
        run_example("5x5 known factors", ptr, pat, make_F(5), lay, {}, false);
    }
    {   // 7x7
        vector<int> ptr{0, 2, 3, 5, 7}; auto pat = dense_blocks(ptr, {{0,0},{2,0},{3,0}, {1,1},{2,1}, {0,2},{1,2},{2,2},{3,2}, {0,3},{2,3},{3,3}});
        vector<Layout> lay = {{0, 2, {3, 4, 5, 6}, {3, 4, 5, 6}}, {2, 1, {3, 4}, {3, 4}}, {3, 2, {5, 6}, {5, 6}}, {5, 2, {}, {}}};
        // the 7x7 pattern of DESIGN_v0 section 5 has no blocks S0<->S1 and S1<->S3: the known factors are zero there (M = L U then has no entries outside the pattern)
        auto Fm = make_F(7); for (int i = 0; i < 2; ++i) { Fm[2][i] = 0; Fm[i][2] = 0; }
        for (int j = 5; j < 7; ++j) { Fm[2][j] = 0; Fm[j][2] = 0; }   // S1 is not coupled to S3 either (no block (S1,S3), (S3,S1))
        run_example("7x7 known factors", ptr, pat, Fm, lay, {}, false);
    }
    {   // packed BTF example: blocks of size 1, 3, 2 (pack width 6) and a 5-block (widths 2,3); block-diagonal factors
        vector<int> ptr{0, 1, 2, 4, 6, 8, 11};
        auto pat = dense_blocks(ptr, {{0,0},{1,1},{2,2},{1,2},{2,1},{3,3},{4,4},{5,5},{4,5},{5,4}});
        auto Fm = make_F(11); for (int i = 0; i < 11; ++i) for (int j = 0; j < 11; ++j) { auto blk = [](int c) { return c < 1 ? 0 : c < 4 ? 1 : c < 6 ? 2 : 3; }; if (blk(i) != blk(j)) Fm[i][j] = 0; }
        vector<Layout> lay = {{0, 6, {}, {}}, {6, 2, {8, 9, 10}, {8, 9, 10}}, {8, 3, {}, {}}};
        // the pack holds a 6x6 dense block diagonal matrix: entries of different blocks inside the pack are exact zeros in the input and in the result (+0)
        PlanArtifacts art; golden::Result g;
        run_example("packed BTF known factors", ptr, pat, Fm, lay, {0, 1, 4, 6, 11}, true, &art, &g);
        EXPECT(art.packed[0] && art.width[0] == 6, "pack shape");
    }
    // ============ ISA_v0.1: PIVCHK on a unit segment. 20 1x1 BTF blocks with values i + 1, except block 5 = +0 and block 9 = -0 and block 13 = a subnormal (DAZ: zero):
    //  expected: the three are replaced by copysign(floor, p) (floor 1e-13 by default) and recorded (columns 5, 9, 13, kind 1); everything else is unchanged.
    {
        vector<int> ptr; for (int i = 0; i <= 20; ++i) ptr.push_back(i); std::set<std::pair<int,int>> e; for (int i = 0; i < 20; ++i) e.insert({i, i});
        Example x(ptr, e); vector<Entry> ent;
        for (int i = 0; i < 20; ++i) ent.push_back({uint32_t(i), uint32_t(i), i == 5 ? 0.0f : i == 9 ? -0.0f : i == 13 ? F(0x00000005u) : float(i + 1)});
        PlanInput in; in.n = 20; in.sym = &x.sym; in.plan = &x.plan; in.entries = &ent; for (int i = 0; i <= 20; ++i) in.btf_bounds.push_back(i);
        PlanOptions po; po.order_mode = 0; PlanArtifacts art; PlanReport r = run_planner(in, po, &art);
        EXPECT(r.static_ok && r.pivchks == 1 && art.fact.size() == 128, "PIVCHK plan");
        for (int sched = 0; sched < 3; ++sched) {
            golden::Options o; o.schedule = sched;
            golden::Result g = golden::run(art.memq.data(), art.memq.size(), art.compq.data(), art.compq.size(), art.diagq.data(), art.diagq.size(), art.fact.data(), art.fact.size(), o);
            EXPECT(g.ok && g.pivchks == 1 && g.pivots.size() == 3 && g.pivots[0].column == 5 && g.pivots[1].column == 9 && g.pivots[2].column == 13 && g.pivots[0].kind == 1, "PIVCHK: three replaced pivots, recorded with their columns");
            float out[20]; std::memcpy(out, g.image.data(), sizeof out); bool okv = true;
            for (int i = 0; i < 20; ++i) { const uint32_t want = i == 5 || i == 13 ? B(1e-13f) : i == 9 ? B(-1e-13f) : B(float(i + 1)); okv = okv && B(out[i]) == want; }
            EXPECT(okv, "PIVCHK: +0 and the subnormal -> +1e-13, -0 -> -1e-13, the rest unchanged");
        }
    }
    // ============ ISA_v0.1: ring and source-buffer hazards on the 7x7 (next-fit plan; LOAD S1 has no wait, so DIAG S1 can run before TRSM S0) ============
    {
        vector<int> ptr{0, 2, 3, 5, 7}; auto pat = dense_blocks(ptr, {{0,0},{2,0},{3,0}, {1,1},{2,1}, {0,2},{1,2},{2,2},{3,2}, {0,3},{2,3},{3,3}});
        Example x(ptr, pat); vector<Entry> ent; for (auto q : pat) ent.push_back({uint32_t(q.first), uint32_t(q.second), q.first == q.second ? 8.0f : 0.5f});
        PlanInput in; in.n = 7; in.sym = &x.sym; in.plan = &x.plan; in.entries = &ent; PlanOptions po; po.order_mode = 0; po.merge_alpha = -1; PlanArtifacts a8; run_planner(in, po, &a8);
        po.ring_depth = 1; PlanArtifacts a1; run_planner(in, po, &a1);
        auto go = [&](const PlanArtifacts& a, uint32_t ring, int sched) { golden::Options o; o.ring_depth = ring; o.schedule = sched; return golden::run(a.memq.data(), a.memq.size(), a.compq.data(), a.compq.size(), a.diagq.data(), a.diagq.size(), a.fact.data(), a.fact.size(), o); };
        golden::Result g8 = go(a8, 8, 0), g1 = go(a1, 1, 2), bad = go(a8, 1, 2);
        EXPECT(g8.ok && g1.ok && g1.image == g8.image, "R = 1 plan on a 1-slot ring gives the same result as R = 8");
        EXPECT(!bad.ok && bad.error.find("overwrites ring slot 0") != std::string::npos, "R = 8 plan on a 1-slot ring: DIAG 2 overwrites slot 0 before TRSM 1 (golden hazard)");
        // every source here has n_vec <= 4096, so all three APPLY_GROUPs read the source buffer (a wrong copy would change the known-factor images above)
        EXPECT(g8.srcbuf_groups == 3, "7x7: the three APPLY_GROUPs read the source buffer");
        {   // GROUP S1 pointing at S0's source-buffer region (sb_off 0 instead of 8): the golden must refuse to read another shape's vectors
            auto c = a8.compq; size_t p = 0; int groups = 0;
            for (;;) { const uint32_t op = c[p] >> 28; if (op == COMP_TRSM) { TrsmInstr t; dec_trsm(c.data() + p, c.data() + c.size(), t); p += t.words(); continue; }
                       if (op != COMP_APPLY) break; GroupHeader h; dec_group_header(c.data() + p, c.data() + c.size(), h);
                       if (++groups == 2) { c[p + 1 + h.nwait + 4] = sb_word(0, 1); break; }
                       p += h.header_words(); for (uint32_t k = 0; k < h.n_targets; ++k) { TargetRec tr; dec_target(c.data() + p, c.data() + c.size(), tr); p += tr.words(); } }
            golden::Options o; golden::Result gb = golden::run(a8.memq.data(), a8.memq.size(), c.data(), c.size(), a8.diagq.data(), a8.diagq.size(), a8.fact.data(), a8.fact.size(), o);
            EXPECT(!gb.ok && gb.error.find("source-buffer slot") != std::string::npos, "golden: an APPLY_GROUP reading another shape's source-buffer slots is a hazard");
        }
    }
    std::printf("ALL CHECKS PASSED (%d checks)\n", g_checks);
    return 0;
}
