// fpga_plan_stats.cpp — dump the statistics that size a supernodal FPGA LU
// accelerator from a HiSLU SupernodePlan. Read-only: it never changes the plan.
//
// Hook (src/api/reusable_lu.cpp, right after make_supernode_plan):
//     if (const char* d = std::getenv("HISLU_FPGA_STATS"))
//         hislu_fpga_stats(plan, hislu_nested_node_to_region(),
//                          hislu_nested_regions(), d);
// Add this file to the HiSLU sources in CMakeLists.txt.
//
// Definitions (supernode indices, block rows/cols are supernodes):
//   Lrows(s) = block rows i > s in block column s
//   Ucols(s) = block columns j > s in block row s
//   source s updates T(i,j) for every i in Lrows(s), j in Ucols(s)
//   owner(i,j) = min(i,j): the supernode whose diagonal/panel step consumes T(i,j)
//   an "owner group" = all of source s's updates whose owner is o
// Outputs in out_dir: summary.txt, supernodes.csv, update_shapes.csv, regions.csv
#include "fpga_plan_stats.h"
#include "analysis/supernode/plan.h"
#include "analysis/supernode/structure.h"
#include "ordering/nested_dissection_ordering.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <map>
#include <string>
#include <tuple>
#include <vector>

namespace {
struct Hist {
    std::map<long long, long long> bins;
    void add(long long v, long long count = 1) { bins[v] += count; }
};
// Power-of-two buckets for heavy-tailed quantities: 0, 1, 2-3, 4-7, ...
long long bucket(long long v) {
    if (v <= 1) return v;
    long long b = 1;
    while (b * 2 <= v) b *= 2;
    return b;
}
void print_hist(FILE* f, const char* title, const Hist& h, bool pow2) {
    long long total = 0;
    for (auto& kv : h.bins) total += kv.second;
    std::fprintf(f, "\n[%s] total=%lld\n", title, total);
    long long cum = 0;
    for (auto& kv : h.bins) {
        cum += kv.second;
        if (pow2 && kv.first > 1)
            std::fprintf(f, "  %lld-%lld\t%lld\t%.2f%%\tcum %.2f%%\n", kv.first, kv.first * 2 - 1,
                         kv.second, 100.0 * kv.second / total, 100.0 * cum / total);
        else
            std::fprintf(f, "  %lld\t%lld\t%.2f%%\tcum %.2f%%\n", kv.first, kv.second,
                         100.0 * kv.second / total, 100.0 * cum / total);
    }
}
}  // namespace

void hislu_fpga_stats(const SupernodePlan& plan, const std::vector<int>& node_to_region,
                      const std::vector<Region>& regions, const char* out_dir) {
    hislu_fpga_stats(plan, node_to_region, regions, out_dir, FpgaStatsMeta());
}

void hislu_fpga_stats(const SupernodePlan& plan, const std::vector<int>& node_to_region,
                      const std::vector<Region>& regions, const char* out_dir,
                      const FpgaStatsMeta& meta) {
    const unsigned count = plan.width.size();
    const std::string dir(out_dir);
    BlockRows rows = transpose_blocks(plan);

    std::vector<unsigned> nl(count), nu(count), lrows(count), ucols(count), level(count),
        in_groups(count), out_groups(count), region(count, 0), max_l(count), max_u(count);
    std::vector<double> diag_flops(count), panel_flops(count), update_macs(count), cost(count);
    std::map<std::tuple<unsigned, unsigned, unsigned>, long long> shapes;  // (m,n,w) -> tasks
    Hist width_h, nl_h, nu_h, pairs_h, in_h, out_h, block_elems_h;
    long long blocks = 0, values = 0, update_tasks = 0, panel_tasks = 0;
    double total_update = 0, total_diag = 0, total_panel = 0;
    std::vector<long long> lshape(count, 0);  // elements of the L-shape owned by s (diag + column panel + row panel)

    for (unsigned s = 0; s < count; ++s) {
        const unsigned w = plan.width[s];
        width_h.add(w);
        if (!node_to_region.empty()) region[s] = node_to_region[plan.ptr[s]];
        for (unsigned q = plan.block_ptr[s]; q < plan.block_ptr[s + 1]; ++q) {
            const unsigned r = plan.block_rows[q];
            ++blocks;
            values += (long long)plan.width[r] * w;
            block_elems_h.add(bucket((long long)plan.width[r] * w));
            if (r >= s) lshape[s] += (long long)plan.width[r] * w;
            if (r > s) { ++nl[s]; lrows[s] += plan.width[r]; max_l[s] = r; }
        }
        for (unsigned q = rows.ptr[s]; q < rows.ptr[s + 1]; ++q) {
            const unsigned j = rows.columns[q];
            if (j > s) { ++nu[s]; ucols[s] += plan.width[j]; max_u[s] = j; lshape[s] += (long long)w * plan.width[j]; }
        }
        // Same flop conventions as HiSLU's region_work estimate.
        diag_flops[s] = w + double(w) * (w - 1) / 2 + double(w) * (w - 1) * (2.0 * w - 1) / 3;
        panel_flops[s] = double(lrows[s]) * w * w + (w > 1 ? double(ucols[s]) * w * (w - 1) : 0);
        update_macs[s] = double(lrows[s]) * ucols[s] * w;
        panel_tasks += nl[s] + (w > 1 ? nu[s] : 0);
        update_tasks += (long long)nl[s] * nu[s];
        total_update += update_macs[s];
        total_diag += diag_flops[s];
        total_panel += panel_flops[s];
        nl_h.add(bucket(nl[s]));
        nu_h.add(bucket(nu[s]));
        pairs_h.add(bucket((long long)nl[s] * nu[s]));
    }
    // Update shapes: every (i in L, j in U) pair of source s is one HiSLU UpdateTask.
    for (unsigned s = 0; s < count; ++s) {
        if (!nl[s] || !nu[s]) continue;
        std::map<unsigned, long long> mw, nw;
        for (unsigned q = plan.block_ptr[s]; q < plan.block_ptr[s + 1]; ++q)
            if (plan.block_rows[q] > s) ++mw[plan.width[plan.block_rows[q]]];
        for (unsigned q = rows.ptr[s]; q < rows.ptr[s + 1]; ++q)
            if (rows.columns[q] > s) ++nw[plan.width[rows.columns[q]]];
        for (auto& a : mw)
            for (auto& b : nw) shapes[{a.first, b.first, plan.width[s]}] += a.second * b.second;
    }
    // first_update[o] = first source (in supernode order) that updates owner o; o itself if none.
    std::vector<unsigned> first_update(count);
    for (unsigned s = 0; s < count; ++s) first_update[s] = s;
    // Owner groups: owners of source s are L rows o <= max U and U cols o <= max L.
    for (unsigned s = 0; s < count; ++s) {
        if (!nl[s] || !nu[s]) continue;
        std::vector<unsigned> owners;
        for (unsigned q = plan.block_ptr[s]; q < plan.block_ptr[s + 1]; ++q) {
            unsigned i = plan.block_rows[q];
            if (i > s && i <= max_u[s]) owners.push_back(i);
        }
        for (unsigned q = rows.ptr[s]; q < rows.ptr[s + 1]; ++q) {
            unsigned j = rows.columns[q];
            if (j > s && j <= max_l[s]) owners.push_back(j);
        }
        std::sort(owners.begin(), owners.end());
        owners.erase(std::unique(owners.begin(), owners.end()), owners.end());
        out_groups[s] = owners.size();
        for (unsigned o : owners) { ++in_groups[o]; first_update[o] = std::min(first_update[o], s); }
    }
    for (unsigned s = 0; s < count; ++s) { in_h.add(bucket(in_groups[s])); out_h.add(bucket(out_groups[s])); }

    // Global dependency levels and weighted critical path. s -> every L row / U col > s.
    // Cost model (placeholders to sweep, not hardware facts): per-task overhead
    // + flops / (2 * macs_per_cycle).
    const double overheads[] = {0, 100, 500, 1840};
    const double macs_per_cycle = 64;  // e.g. one 8x8 FP32 MAC array
    unsigned depth = 0;
    for (unsigned s = 0; s < count; ++s) {
        auto relax = [&](unsigned j) { level[j] = std::max(level[j], level[s] + 1); };
        for (unsigned q = plan.block_ptr[s]; q < plan.block_ptr[s + 1]; ++q)
            if (plan.block_rows[q] > s) relax(plan.block_rows[q]);
        for (unsigned q = rows.ptr[s]; q < rows.ptr[s + 1]; ++q)
            if (rows.columns[q] > s) relax(rows.columns[q]);
        depth = std::max(depth, level[s] + 1);
    }
    std::vector<std::pair<double, double>> cp;  // (critical path, total) per overhead
    for (double oh : overheads) {
        std::vector<double> finish(count, 0);
        double total = 0, longest = 0;
        for (unsigned s = 0; s < count; ++s) {
            double c = oh + (diag_flops[s] + panel_flops[s] + 2 * update_macs[s]) / (2 * macs_per_cycle);
            if (oh == 100) cost[s] = c;
            // finish[s] holds the latest predecessor finish (pushed below); add own cost.
            finish[s] += c;
            total += c;
            longest = std::max(longest, finish[s]);
            auto push = [&](unsigned j) { finish[j] = std::max(finish[j], finish[s]); };
            for (unsigned q = plan.block_ptr[s]; q < plan.block_ptr[s + 1]; ++q)
                if (plan.block_rows[q] > s) push(plan.block_rows[q]);
            for (unsigned q = rows.ptr[s]; q < rows.ptr[s + 1]; ++q)
                if (rows.columns[q] > s) push(rows.columns[q]);
        }
        cp.push_back({longest, total});
    }

    // ---- additional statistics (TASK_00 step 3). Definitions are repeated in summary.txt. ----
    // E: every (i in L(s), j in U(s)) block pair updates m*n elements once.
    long long E = 0;
    for (unsigned s = 0; s < count; ++s) E += (long long)lrows[s] * ucols[s];
    // Invariant: every block belongs to exactly one L-shape, so the L-shapes partition the padded values.
    { long long sum = 0; for (unsigned s = 0; s < count; ++s) sum += lshape[s];
      if (sum != values) { std::fprintf(stderr, "hislu_fpga_stats: INVARIANT VIOLATED: sum(L-shape)=%lld != padded values=%lld\n", sum, values); std::abort(); } }
    // Largest L-shape.
    unsigned max_lshape_s = 0;
    for (unsigned s = 1; s < count; ++s) if (lshape[s] > lshape[max_lshape_s]) max_lshape_s = s;
    // Single-cluster active set: executing supernodes in index order, an owner o that receives at least one
    // update is resident on the closed step interval [first_update[o], o] (loaded at its first update,
    // factored+stored at step o). Owners that receive no update are loaded just in time and are NOT counted
    // (peak_live). peak_live_transient additionally counts, at each step t, the L-shape of t when t was
    // never updated (the buffer being factored), as a debug upper bound.
    std::vector<long long> live_delta(count + 1, 0);
    for (unsigned o = 0; o < count; ++o)
        if (in_groups[o] > 0) { live_delta[first_update[o]] += lshape[o]; live_delta[o + 1] -= lshape[o]; }
    long long live = 0, peak_live = 0, peak_live_transient = 0; unsigned peak_step = 0, peak_step_transient = 0;
    for (unsigned t = 0; t < count; ++t) {
        live += live_delta[t];
        if (live > peak_live) { peak_live = live; peak_step = t; }
        const long long with_transient = live + (in_groups[t] == 0 ? lshape[t] : 0);
        if (with_transient > peak_live_transient) { peak_live_transient = with_transient; peak_step_transient = t; }
    }
    // Width distribution of supernodes.
    std::vector<int> wsorted(plan.width.begin(), plan.width.end());
    std::sort(wsorted.begin(), wsorted.end());
    const int width_median = wsorted[(count - 1) / 2];  // lower median
    const double width1_frac = double(std::count(wsorted.begin(), wsorted.end(), 1)) / count;
    // Work per source supernode: "upd" = update MACs only; "all" = diag + panel + update MACs
    // (diag/panel use the flop conventions above, counted as MAC-equivalents).
    auto wbucket = [](int w) { return w < 2 ? 0 : w < 4 ? 1 : w < 8 ? 2 : w < 16 ? 3 : w < 32 ? 4 : 5; };
    static const char* bnames[6] = {"1", "2-3", "4-7", "8-15", "16-31", "32+"};
    double upd_b[6] = {0}, all_b[6] = {0}, all_work_total = 0;
    std::vector<double> all_work(count);
    for (unsigned s = 0; s < count; ++s) {
        all_work[s] = diag_flops[s] + panel_flops[s] + update_macs[s];
        all_work_total += all_work[s];
        upd_b[wbucket(plan.width[s])] += update_macs[s];
        all_b[wbucket(plan.width[s])] += all_work[s];
    }
    auto share = [](double a, double b) { return b > 0 ? a / b : 0.0; };
    // Top-level separators. A region counts as ND-separator if it has children. Shared small-block
    // region 0 (no children) is never an ND region. "literal" = every non-shared region with depth <= 1.
    bool have_nd = false;
    for (const auto& r : regions) if (r.left >= 0) have_nd = true;
    double sep_upd = 0, sep_all = 0, lit_upd = 0, lit_all = 0;
    if (have_nd)
        for (unsigned s = 0; s < count; ++s) {
            const unsigned r = region[s];
            if (r >= regions.size()) continue;
            const bool shared0 = (r == 0 && regions[0].left < 0);
            if (shared0 || regions[r].depth > 1) continue;
            lit_upd += update_macs[s]; lit_all += all_work[s];
            if (regions[r].left >= 0) { sep_upd += update_macs[s]; sep_all += all_work[s]; }
        }
    double tail_upd[2] = {0, 0}, tail_all[2] = {0, 0};
    const double tail_pct[2] = {0.01, 0.05};
    unsigned tail_k[2];
    for (int k = 0; k < 2; ++k) {
        tail_k[k] = std::max(1u, (unsigned)std::ceil(tail_pct[k] * count));
        for (unsigned s = count - std::min(count, tail_k[k]); s < count; ++s) { tail_upd[k] += update_macs[s]; tail_all[k] += all_work[s]; }
    }
    const long long V = values;
    const double fp32_bytes = V * 4.0;
    const bool fits8 = fp32_bytes <= 8.0 * 1024 * 1024 * 1024;

    FILE* f = std::fopen((dir + "/summary.txt").c_str(), "w");
    if (!f) { std::perror("hislu_fpga_stats: summary.txt"); return; }
    const unsigned n = plan.ptr.back();
    std::fprintf(f, "n=%u supernodes=%u merged=%d max_width=%d blocks=%lld\n", n, count, plan.merged,
                 plan.max_width, blocks);
    std::fprintf(f, "padded_values=%lld  FP32=%.3f MiB  FP64=%.3f MiB\n", values,
                 values * 4.0 / 1048576, values * 8.0 / 1048576);
    std::fprintf(f, "tasks: diag=%u panel=%lld update(block pairs)=%lld\n", count, panel_tasks, update_tasks);
    std::fprintf(f, "work: diag_flops=%.4g panel_flops=%.4g update_MACs=%.4g\n", total_diag, total_panel, total_update);
    std::fprintf(f, "mean MACs per update block pair=%.2f  per supernode=%.2f\n",
                 update_tasks ? total_update / update_tasks : 0.0, total_update / count);
    std::fprintf(f, "global levels (supernode DAG depth)=%u  mean supernodes per level=%.2f\n", depth,
                 double(count) / depth);
    std::fprintf(f, "\n[critical path, cycles, %g MAC/cycle per PE; overhead = fixed cycles per supernode task]\n",
                 macs_per_cycle);
    std::fprintf(f, "  overhead\tcritical_path\tserial_total\tavg_parallelism\n");
    for (size_t k = 0; k < cp.size(); ++k)
        std::fprintf(f, "  %g\t%.4g\t%.4g\t%.2f\n", overheads[k], cp[k].first, cp[k].second,
                     cp[k].second / cp[k].first);
    print_hist(f, "supernode width", width_h, false);
    print_hist(f, "block elements m*n (pow2 buckets)", block_elems_h, true);
    print_hist(f, "L blocks per source nl (pow2)", nl_h, true);
    print_hist(f, "U blocks per source nu (pow2)", nu_h, true);
    print_hist(f, "update block pairs per source nl*nu (pow2)", pairs_h, true);
    print_hist(f, "owner groups received per supernode (fan-in, pow2)", in_h, true);
    print_hist(f, "owner groups sent per source (fan-out, pow2)", out_h, true);
    // Top update shapes by task count.
    std::vector<std::pair<long long, std::tuple<unsigned, unsigned, unsigned>>> top;
    for (auto& kv : shapes) top.push_back({kv.second, kv.first});
    std::sort(top.rbegin(), top.rend());
    std::fprintf(f, "\n[top update shapes (m,n,w): tasks, share]\n");
    for (size_t k = 0; k < top.size() && k < 30; ++k)
        std::fprintf(f, "  (%u,%u,%u)\t%lld\t%.2f%%\n", std::get<0>(top[k].second), std::get<1>(top[k].second),
                     std::get<2>(top[k].second), top[k].first, 100.0 * top[k].first / std::max(1LL, update_tasks));
    // Hottest owners: the serialization points if updates to one owner must be ordered.
    std::vector<std::pair<unsigned, unsigned>> hot;
    for (unsigned s = 0; s < count; ++s) hot.push_back({in_groups[s], s});
    std::sort(hot.rbegin(), hot.rend());
    std::fprintf(f, "\n[hottest owners: supernode, fan-in groups, width, region]\n");
    for (size_t k = 0; k < hot.size() && k < 20; ++k)
        std::fprintf(f, "  %u\t%u\t%d\t%u\n", hot[k].second, hot[k].first, plan.width[hot[k].second],
                     region[hot[k].second]);

    std::fprintf(f, "\n[additional statistics]\n");
    std::fprintf(f, "matrix=%s ordering=%s W=%d note=%s\n", meta.matrix.c_str(), meta.ordering.c_str(), meta.width, meta.note.c_str());
    std::fprintf(f, "nnz_A=%lld nnz_LU_unpadded=%lld\n", meta.nnz_A, meta.nnz_LU);
    std::fprintf(f, "E=%lld V=%lld E/V=%.6f  (E = sum over update block pairs of m*n; V = padded elements)\n", E, V, V ? double(E) / V : 0.0);
    if (meta.nnz_LU >= 0)
        std::fprintf(f, "pad_ratio=%.6f pad_fraction=%.6f  (pad_ratio = V / nnz_LU; pad_fraction = (V - nnz_LU) / V)\n",
                     meta.nnz_LU ? double(V) / meta.nnz_LU : 0.0, V ? double(V - meta.nnz_LU) / V : 0.0);
    else
        std::fprintf(f, "pad_ratio=n/a pad_fraction=n/a (nnz_LU unknown)\n");
    std::fprintf(f, "factors_fit_8GiB=%d  (FP32 factor values only; instruction stream not counted)\n", fits8 ? 1 : 0);
    std::fprintf(f, "total_update_MACs=%.0f total_all_work=%.0f  (all_work = diag + panel + update, flop-formula MAC equivalents; used for totals and the critical path)\n", total_update, all_work_total);
    std::fprintf(f, "width_median=%d width1_fraction=%.6f\n", width_median, width1_frac);
    std::fprintf(f, "largest_L_shape: supernode=%u elements=%lld FP32=%.6f KiB\n", max_lshape_s, lshape[max_lshape_s], lshape[max_lshape_s] * 4.0 / 1024);
    std::fprintf(f, "single_cluster_active_peak: elements=%lld FP32=%.6f MiB at_step=%u  (supernode index order; updated owners resident on [first update, own step])\n",
                 peak_live, peak_live * 4.0 / 1048576, peak_step);
    std::fprintf(f, "debug_peak_with_transient_factor_buffer: elements=%lld FP32=%.6f MiB at_step=%u  (also counts the never-updated L-shape being factored)\n",
                 peak_live_transient, peak_live_transient * 4.0 / 1048576, peak_step_transient);
    std::fprintf(f, "[work share by source supernode width: bucket, update_MACs share, all_work share]\n");
    for (int b = 0; b < 6; ++b)
        std::fprintf(f, "  w=%s\t%.6f\t%.6f\n", bnames[b], share(upd_b[b], total_update), share(all_b[b], all_work_total));
    std::fprintf(f, "[top-level separator share: basis=%s]\n", have_nd ? "nd" : "tail");
    if (have_nd) {
        std::fprintf(f, "  nd_separators_depth<=1\tupdate_MACs=%.6f\tall_work=%.6f\n", share(sep_upd, total_update), share(sep_all, all_work_total));
        std::fprintf(f, "  debug_nd_all_regions_depth<=1(literal)\tupdate_MACs=%.6f\tall_work=%.6f\n", share(lit_upd, total_update), share(lit_all, all_work_total));
    }
    std::fprintf(f, "  last_1pct(%u supernodes)\tupdate_MACs=%.6f\tall_work=%.6f\n", tail_k[0], share(tail_upd[0], total_update), share(tail_all[0], all_work_total));
    std::fprintf(f, "  last_5pct(%u supernodes)\tupdate_MACs=%.6f\tall_work=%.6f\n", tail_k[1], share(tail_upd[1], total_update), share(tail_all[1], all_work_total));
    std::fclose(f);

    // One-line CSV for aggregation.
    f = std::fopen((dir + "/summary_row.csv").c_str(), "w");
    if (!f) { std::perror("hislu_fpga_stats: summary_row.csv"); return; }
    std::fprintf(f, "matrix,ordering,W,note,n,nnz_A,supernodes,width1_frac,width_median,V,fp32_MiB,nnz_LU,pad_ratio,pad_fraction,fits_8GiB,"
                    "E,E_over_V,total_update_macs,total_all_work,max_lshape_s,max_lshape_elems,max_lshape_KiB,"
                    "peak_active_elems,peak_active_MiB,dbg_peak_transient_elems,dbg_peak_transient_MiB,"
                    "upd_w1,upd_w2_3,upd_w4_7,upd_w8_15,upd_w16_31,upd_w32p,all_w1,all_w2_3,all_w4_7,all_w8_15,all_w16_31,all_w32p,"
                    "top_basis,top_sep_upd,top_sep_all,tail1_upd,tail1_all,tail5_upd,tail5_all,dbg_top_literal_upd,dbg_top_literal_all,"
                    "cp_oh100,serial_oh100,avg_par_oh100\n");
    std::fprintf(f, "%s,%s,%d,%s,%u,%lld,%u,%.6f,%d,%lld,%.6f,%lld,%.6f,%.6f,%d,%lld,%.6f,%.0f,%.0f,%u,%lld,%.6f,%lld,%.6f,%lld,%.6f,",
                 meta.matrix.c_str(), meta.ordering.c_str(), meta.width, meta.note.c_str(), n, meta.nnz_A, count, width1_frac,
                 width_median, V, fp32_bytes / 1048576, meta.nnz_LU,
                 meta.nnz_LU > 0 ? double(V) / meta.nnz_LU : -1.0, meta.nnz_LU >= 0 && V ? double(V - meta.nnz_LU) / V : -1.0,
                 fits8 ? 1 : 0, E, V ? double(E) / V : 0.0, total_update, all_work_total,
                 max_lshape_s, lshape[max_lshape_s], lshape[max_lshape_s] * 4.0 / 1024,
                 peak_live, peak_live * 4.0 / 1048576, peak_live_transient, peak_live_transient * 4.0 / 1048576);
    for (int b = 0; b < 6; ++b) std::fprintf(f, "%.6f,", share(upd_b[b], total_update));
    for (int b = 0; b < 6; ++b) std::fprintf(f, "%.6f,", share(all_b[b], all_work_total));
    // ND-based columns are empty when the ordering has no ND regions (basis=tail).
    char sep_u[32] = "", sep_a[32] = "", lit_u[32] = "", lit_a[32] = "";
    if (have_nd) {
        std::snprintf(sep_u, sizeof sep_u, "%.6f", share(sep_upd, total_update)); std::snprintf(sep_a, sizeof sep_a, "%.6f", share(sep_all, all_work_total));
        std::snprintf(lit_u, sizeof lit_u, "%.6f", share(lit_upd, total_update)); std::snprintf(lit_a, sizeof lit_a, "%.6f", share(lit_all, all_work_total));
    }
    std::fprintf(f, "%s,%s,%s,%.6f,%.6f,%.6f,%.6f,%s,%s,%.6g,%.6g,%.4f\n", have_nd ? "nd" : "tail", sep_u, sep_a,
                 share(tail_upd[0], total_update), share(tail_all[0], all_work_total), share(tail_upd[1], total_update), share(tail_all[1], all_work_total),
                 lit_u, lit_a, cp[1].first, cp[1].second, cp[1].second / cp[1].first);
    std::fclose(f);

    f = std::fopen((dir + "/supernodes.csv").c_str(), "w");
    if (!f) { std::perror("hislu_fpga_stats: supernodes.csv"); return; }
    std::fprintf(f, "s,first_col,width,region,level,nl,nu,lrows,ucols,diag_flops,panel_flops,update_macs,"
                    "in_groups,out_groups,cost_oh100\n");
    for (unsigned s = 0; s < count; ++s)
        std::fprintf(f, "%u,%d,%d,%u,%u,%u,%u,%u,%u,%.0f,%.0f,%.0f,%u,%u,%.1f\n", s, plan.ptr[s], plan.width[s],
                     region[s], level[s], nl[s], nu[s], lrows[s], ucols[s], diag_flops[s], panel_flops[s],
                     update_macs[s], in_groups[s], out_groups[s], cost[s]);
    std::fclose(f);

    f = std::fopen((dir + "/update_shapes.csv").c_str(), "w");
    if (!f) { std::perror("hislu_fpga_stats: update_shapes.csv"); return; }
    std::fprintf(f, "m,n,w,tasks\n");
    for (auto& kv : shapes)
        std::fprintf(f, "%u,%u,%u,%lld\n", std::get<0>(kv.first), std::get<1>(kv.first), std::get<2>(kv.first),
                     kv.second);
    std::fclose(f);

    f = std::fopen((dir + "/regions.csv").c_str(), "w");
    if (!f) { std::perror("hislu_fpga_stats: regions.csv"); return; }
    std::vector<long long> r_super(regions.size()), r_values(regions.size());
    std::vector<double> r_work(regions.size());
    for (unsigned s = 0; s < count && !regions.empty(); ++s) {
        if (region[s] >= regions.size()) continue;
        ++r_super[region[s]];
        r_work[region[s]] += diag_flops[s] + panel_flops[s] + 2 * update_macs[s];
        // L-shape owned by s: column blocks (i >= s) plus row blocks (s, j > s).
        for (unsigned q = plan.block_ptr[s]; q < plan.block_ptr[s + 1]; ++q)
            if (plan.block_rows[q] >= s) r_values[region[s]] += (long long)plan.width[plan.block_rows[q]] * plan.width[s];
        for (unsigned q = rows.ptr[s]; q < rows.ptr[s + 1]; ++q)
            if (rows.columns[q] > s) r_values[region[s]] += (long long)plan.width[s] * plan.width[rows.columns[q]];
    }
    std::fprintf(f, "region,parent,left,right,depth,supernodes,flops,lshape_values\n");
    for (size_t r = 0; r < regions.size(); ++r)
        std::fprintf(f, "%zu,%d,%d,%d,%d,%lld,%.0f,%lld\n", r, regions[r].parent, regions[r].left, regions[r].right,
                     regions[r].depth, r_super[r], r_work[r], r_values[r]);
    std::fclose(f);
}
