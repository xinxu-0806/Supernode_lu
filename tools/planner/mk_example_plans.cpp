// mk_example_plans — writes planner directories (memq.bin, compq.bin, diagq.bin, fact.bin, structure.bin, isa_regs.txt) for the hand-derived examples of the
// self-tests, for the M0 level tests (TASK_M0 L2: block diagonal, 5x5 without APPLY; L3): 5x5 (widths 2,3), 7x7 (widths 2,1,2,2; DESIGN_v0 section 5), the packed-BTF example. Diagonally
// dominant values (no zero pivot). Usage: mk_example_plans OUTDIR   (creates OUTDIR/ex5x5, OUTDIR/ex7x7, OUTDIR/expack, ex7x7_nosb: source buffer unused,
// ex7x7_level, exdiag, ex5x5_nogrp: APPLY_GROUPs dropped)
#include "test_common.h"
#include <sys/stat.h>
int g_checks = 0;
static void plan(const std::string& dir, std::vector<int> ptr, const std::set<std::pair<int, int>>& pat, std::vector<uint32_t> btf, bool order_level, bool nosb = false, bool nogrp = false, const std::vector<uint32_t>* diag_bits = nullptr) {
    Example x(ptr, pat); std::vector<Entry> ent;
    for (auto e : pat) { float v = e.first == e.second ? float(40 + e.first) : float(((e.first * 7 + e.second * 3) % 9) - 4) * 0.25f; if (diag_bits && e.first == e.second) std::memcpy(&v, &(*diag_bits)[e.first], 4); ent.push_back({uint32_t(e.first), uint32_t(e.second), v}); }
    PlanInput in; in.n = ptr.back(); in.sym = &x.sym; in.plan = &x.plan; in.entries = &ent; in.btf_bounds = btf;
    PlanOptions o; o.order_mode = 0; o.merge_alpha = -1; o.out_dir = dir; if (order_level) o.order_mode = 2; o.test_no_srcbuf = nosb; o.test_no_groups = nogrp;
    mkdir(dir.c_str(), 0755); PlanReport r = run_planner(in, o, nullptr);
    std::printf("%s: shapes %llu groups %llu static %s\n", dir.c_str(), (unsigned long long)r.supernodes, (unsigned long long)r.groups, r.static_ok ? "ok" : r.static_first_message.c_str());
}
int main(int argc, char** argv) {
    if (argc != 2) { std::fprintf(stderr, "usage: mk_example_plans OUTDIR\n"); return 2; }
    const std::string o = argv[1]; mkdir(o.c_str(), 0755);
    { std::vector<int> p{0, 2, 5}; auto pat = dense_blocks(p, {{0,0},{1,0},{0,1},{1,1}}); plan(o + "/ex5x5", p, pat, {}, false); plan(o + "/ex5x5_nogrp", p, pat, {}, false, false, true); }
    {   // exbound: 24 supernodes of width 1 whose diagonal entries are the boundary values of the zero-pivot rule (the same list as make_synth.py pivb), through DIAG
        std::vector<uint32_t> vb = {0x00000000, 0x80000000, 0x00000001, 0x80000001, 0x007FFFFF, 0x807FFFFF, 0x00800000, 0x80800000, 0x7F800000, 0xFF800000, 0x7FC00000, 0xFFC00000,
                                    0x7F800001, 0x7FFFFFFF, 0x3F800000, 0xBF800000, 0x3A000000, 0x39FFFFFF, 0x3A000001, 0xBA000000, 0xB9FFFFFF, 0xBA000001, 0x7F7FFFFF, 0xFF7FFFFF};
        std::vector<int> p; for (int i = 0; i <= 24; ++i) p.push_back(i);
        std::set<std::pair<int, int>> pat; for (int i = 0; i < 24; ++i) pat.insert({i, i});
        plan(o + "/exbound", p, pat, {}, false, false, false, &vb);
    }
    for (int W : {1, 2, 3, 4, 6, 8, 12, 16}) {   // exw<W>: 8 diagonal blocks of width W (DIAG timing by width, docs/M0_STOP_C_REPORT.md)
        std::vector<int> p; for (int i = 0; i <= 8; ++i) p.push_back(i * W);
        std::vector<std::pair<int, int>> b; for (int i = 0; i < 8; ++i) b.push_back({i, i});
        plan(o + "/exw" + std::to_string(W), p, dense_blocks(p, b), {}, false);
    }
    for (int B : {2, 4}) {   // expk<B>: 16 / B BTF blocks of size B, packed by the planner into one width-16 supernode (diag_w = B)
        std::vector<int> p; std::vector<uint32_t> btf; for (int i = 0; i <= 16 / B; ++i) { p.push_back(i * B); btf.push_back(i * B); }
        std::vector<std::pair<int, int>> b; for (int i = 0; i < 16 / B; ++i) b.push_back({i, i});
        plan(o + "/expk" + std::to_string(B), p, dense_blocks(p, b), btf, false);
    }
    { std::vector<int> p{0, 2, 5, 8}; plan(o + "/exdiag", p, dense_blocks(p, {{0,0},{1,1},{2,2}}), {}, false); }
    { std::vector<int> p{0, 2, 3, 5, 7}; auto pat = dense_blocks(p, {{0,0},{2,0},{3,0}, {1,1},{2,1}, {0,2},{1,2},{2,2},{3,2}, {0,3},{2,3},{3,3}});
      plan(o + "/ex7x7", p, pat, {}, false); plan(o + "/ex7x7_level", p, pat, {}, true); plan(o + "/ex7x7_nosb", p, pat, {}, false, true); }
    { std::vector<int> p{0, 1, 2, 4, 6, 8, 11}; plan(o + "/expack", p, dense_blocks(p, {{0,0},{1,1},{2,2},{1,2},{2,1},{3,3},{4,4},{5,5},{4,5},{5,4}}), {0, 1, 4, 6, 11}, false); }
    return 0;
}
