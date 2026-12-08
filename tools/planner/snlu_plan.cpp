// snlu_plan — planner driver: matrix -> fixed preprocessing chain -> planner (+ static checks) -> files and a one-row report.
// Usage: snlu_plan --mtx FILE --out DIR [--name NAME] [--pool ADDRS] [--no-pack] [--virtual] [--no-fact] [--width W] [--merge ALPHA (default 1; < 0: no merge)] [--policy next|first|earliest]
//                  [--ring R (INV_RING_DEPTH, default 8)] [--interleave W] [--interleave-lat L] [--order 0|1|2 (naive, by level, by level in blocks)] [--unit-run N (PIVCHK runs, default 16; 0: no PIVCHK)] [--export DIR]
// Output in DIR: memq.bin compq.bin diagq.bin fact.bin structure.bin precond.bin isa_regs.txt target_ids.bin plan_report.txt
// Exit status: 0 ok, 1 error, 3 skipped, 4 skipped (HiSLU 32-bit limit), 5 static check failed.
#include "preprocess.h"
#include "ordering/worker_pool.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/stat.h>

static void mkdir_p(const std::string& p) { for (size_t i = 1; i <= p.size(); ++i) if (i == p.size() || p[i] == '/') mkdir(p.substr(0, i).c_str(), 0755); }

int main(int argc, char** argv) {
    if (argc == 2 && std::strcmp(argv[1], "--hislu-nd-worker") == 0) return metis_worker_main();
    std::string mtx, out, name, export_dir; PlanOptions po; PreOptions pro; bool no_fact = false, stats_only = false;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--mtx" && i + 1 < argc) mtx = argv[++i];
        else if (a == "--out" && i + 1 < argc) out = argv[++i];
        else if (a == "--name" && i + 1 < argc) name = argv[++i];
        else if (a == "--pool" && i + 1 < argc) po.pool_addrs = std::atoi(argv[++i]);
        else if (a == "--width" && i + 1 < argc) pro.width = std::atoi(argv[++i]);
        else if (a == "--no-pack") po.pack_btf = false;
        else if (a == "--virtual") po.force_virtual_pool = true;
        else if (a == "--next-fit") po.alloc_policy = PlanOptions::NEXT_FIT;
        else if (a == "--policy" && i + 1 < argc) { std::string p = argv[++i]; po.alloc_policy = p == "first" ? PlanOptions::FIRST_FIT : p == "earliest" ? PlanOptions::EARLIEST_FREED : PlanOptions::NEXT_FIT; }
        else if (a == "--merge" && i + 1 < argc) po.merge_alpha = std::atof(argv[++i]);
        else if (a == "--ring" && i + 1 < argc) po.ring_depth = std::atoi(argv[++i]);
        else if (a == "--interleave" && i + 1 < argc) po.interleave_window = std::atoi(argv[++i]);
        else if (a == "--order" && i + 1 < argc) po.order_mode = std::atoi(argv[++i]);
        else if (a == "--store-lead" && i + 1 < argc) po.store_lead = std::atoi(argv[++i]);
        else if (a == "--test-no-groups") po.test_no_groups = true;
        else if (a == "--test-no-srcbuf") po.test_no_srcbuf = true;
        else if (a == "--sb-vecs" && i + 1 < argc) po.sb_vecs = std::atoi(argv[++i]);
        else if (a == "--sb-policy" && i + 1 < argc) po.sb_policy = std::atoi(argv[++i]);
        else if (a == "--interleave-lat" && i + 1 < argc) po.interleave_lat = std::atoi(argv[++i]);
        else if (a == "--unit-run" && i + 1 < argc) { const int k = std::atoi(argv[++i]); po.unit_btf_batch = k > 0; if (k > 0) po.unit_run_min = k; }
        else if (a == "--no-fact") no_fact = true;
        else if (a == "--stats-only") { no_fact = true; stats_only = true; }
        else if (a == "--export" && i + 1 < argc) export_dir = argv[++i];
        else { std::fprintf(stderr, "unknown or incomplete argument: %s\n", argv[i]); return 1; }
    }
    if (mtx.empty() || out.empty()) { std::fprintf(stderr, "usage: snlu_plan --mtx FILE --out DIR [--name NAME] [--pool ADDRS] [--no-pack] [--virtual] [--no-fact] [--width W]\n"); return 1; }
    if (name.empty()) name = mtx;
    mkdir_p(out); po.out_dir = stats_only ? std::string() : out; pro.want_entries = !no_fact;   // --stats-only: plan_report.txt only, no stream files
    Preprocessed pre;
    int rc = preprocess_matrix(mtx, pro, pre);
    std::string report;
    auto kv = [&](const char* k, const std::string& v) { report += std::string(k) + "=" + v + "\n"; };
    auto u = [](unsigned long long v) { return std::to_string(v); };
    auto d = [](double v) { char b[64]; std::snprintf(b, sizeof b, "%.3f", v); return std::string(b); };
    kv("matrix", name); kv("status", rc ? pre.status_text : "ok");
    if (rc) { std::fprintf(stderr, "%s: %s\n", name.c_str(), pre.status_text.c_str()); FILE* f = std::fopen((out + "/plan_report.txt").c_str(), "w"); if (f) { std::fputs(report.c_str(), f); std::fclose(f); } return rc; }
    std::printf("%s: n=%u nnz_A=%llu preprocessing read %.1fs match %.1fs order %.1fs fill %.1fs plan %.1fs; supernodes %zu; BTF blocks %zu\n", name.c_str(), pre.A.n, pre.info.nnz_A, pre.t_read, pre.t_match, pre.t_order, pre.t_fill, pre.t_plan, pre.plan.width.size(), pre.bounds.size() - 1);
    if (!no_fact && (pre.pattern_mismatch_columns || pre.entries_nonfinite)) std::fprintf(stderr, "WARNING: pattern mismatch columns %llu, non-finite scaled entries %llu\n", pre.pattern_mismatch_columns, pre.entries_nonfinite);
    PlanInput in; in.n = pre.A.n; in.sym = pre.sym.get(); in.plan = &pre.plan; in.btf_bounds = pre.bounds; in.entries = no_fact ? nullptr : &pre.entries;
    PlanArtifacts art; PlanReport r = run_planner(in, po, export_dir.empty() ? nullptr : &art);
    write_precond(out + "/precond.bin", pre);
    if (!export_dir.empty()) {   // experiment E: preprocessed matrix for the baseline solvers (format: docs/EXPORT_FORMAT.md)
        mkdir_p(export_dir); const unsigned n = pre.A.n;
        std::vector<unsigned> prow(n), pcol(n); for (unsigned k = 0; k < n; ++k) { prow[k] = pre.row_perm[pre.perm[k]]; pcol[k] = pre.perm[k]; }
        auto vec_u = [&](const std::string& f, const std::vector<unsigned>& v, const char* what) { FILE* g = std::fopen((export_dir + "/" + f).c_str(), "w"); std::fprintf(g, "%% %s, n = %u, 0-based\n", what, n); for (unsigned x : v) std::fprintf(g, "%u\n", x); std::fclose(g); };
        auto vec_d = [&](const std::string& f, const std::vector<double>& v, const char* what) { FILE* g = std::fopen((export_dir + "/" + f).c_str(), "w"); std::fprintf(g, "%% %s, n = %u\n", what, n); for (double x : v) std::fprintf(g, "%.17g\n", x); std::fclose(g); };
        vec_u("perm_row.txt", prow, "row k of B is row perm_row[k] of A"); vec_u("perm_col.txt", pcol, "column i of B is column perm_col[i] of A");
        vec_d("scale_row.txt", pre.row_scale, "row scale, indexed by the ORIGINAL row of A"); vec_d("scale_col.txt", pre.col_scale, "column scale, indexed by the ORIGINAL column of A");
        { FILE* g = std::fopen((export_dir + "/btf_bounds.txt").c_str(), "w"); std::fprintf(g, "%% BTF block boundaries in the order of B (blocks [b_j, b_{j+1}))\n"); for (unsigned x : pre.bounds) std::fprintf(g, "%u\n", x); std::fclose(g); }
        { FILE* g = std::fopen((export_dir + "/supernodes.txt").c_str(), "w"); std::fprintf(g, "%% supernode partition of B after packing%s: first_column width packed\n", po.merge_alpha >= 0 ? " and merging" : "");
          for (size_t t = 0; t < art.first.size(); ++t) std::fprintf(g, "%u %u %d\n", art.first[t], art.width[t], (int)art.packed[t]); std::fclose(g); }
        FILE* g = std::fopen((export_dir + "/B.mtx").c_str(), "w");
        std::fprintf(g, "%%%%MatrixMarket matrix coordinate real general\n%% B = P_r D_r A D_c P_c of %s (supernode_lu preprocessing: MC64 scaling + BTF + dense-last c=10 + ND), explicit zeros kept, FP64\n%u %u %llu\n", name.c_str(), n, n, (unsigned long long)pre.A.row_ptr[n]);
        for (unsigned k = 0; k < n; ++k) { const unsigned old = prow[k];
            for (unsigned q = pre.A.row_ptr[old]; q < pre.A.row_ptr[old + 1]; ++q) { const unsigned c = pre.A.col_indices[q]; std::fprintf(g, "%u %u %.17g\n", k + 1, pre.inv[c] + 1, pre.A.values[q] * (pre.row_scale[old] * pre.col_scale[c])); } }
        std::fclose(g);
    }
    kv("n", u(pre.A.n)); kv("nnz_A", u(pre.info.nnz_A)); kv("nnz_LU", u(r.nnz_LU)); kv("explicit_zeros", u(pre.info.explicit_zeros));
    kv("btf_blocks", u(r.blocks_btf)); kv("btf_blocks_small", u(r.blocks_small)); kv("btf_blocks_packed", u(r.blocks_packed)); kv("btf_blocks_size1", u(r.blocks_size1)); kv("dense_moved", u(pre.dense_moved));
    kv("pattern_mismatch_columns", u(pre.pattern_mismatch_columns)); kv("entries_nonfinite", u(pre.entries_nonfinite)); kv("off_block_entries", u(pre.off_block_entries)); kv("scatter_missing", u(r.scatter_missing));
    kv("supernodes_hislu", u(r.supernodes_hislu)); kv("supernodes", u(r.supernodes)); kv("packs", u(r.packs)); kv("factors_before", u(r.factors_before)); kv("factors_after", u(r.factors_after));
    kv("groups", u(r.groups)); kv("targets", u(r.targets)); kv("arms_v", u(r.arms_v)); kv("arms_h", u(r.arms_h)); kv("loads", u(r.loads)); kv("stores", u(r.stores)); kv("comps", u(r.comps)); kv("diags", u(r.diags)); kv("pivchks", u(r.pivchks)); kv("unit_blocks", u(r.unit_blocks)); kv("ring_depth", u(po.ring_depth)); kv("interleave_window", u(po.interleave_window)); kv("hoisted", u(r.hoisted)); kv("order_mode", u(po.order_mode)); kv("levels", u(r.levels)); kv("order_blocks", u(r.order_blocks)); kv("order_block_frac", std::to_string(r.order_block_frac)); kv("virtual_aliased", r.virtual_aliased ? "1" : "0"); kv("cp_waits_comp", u(r.cp_waits_comp)); kv("sb_enabled", u(r.sb_enabled)); kv("sb_off_big", u(r.sb_off_big)); kv("sb_off_busy", u(r.sb_off_busy)); kv("sb_beats", u(r.sb_beats)); kv("pool_src_beats", u(r.pool_src_beats)); kv("unit_run_min", u(po.unit_btf_batch ? po.unit_run_min : 0));
    kv("memq_bytes", u(r.mem_bytes)); kv("compq_bytes", u(r.comp_bytes)); kv("diagq_bytes", u(r.diag_bytes)); kv("compq_header_bytes", u(r.comp_hdr_bytes)); kv("compq_subhead_bytes", u(r.comp_sub_bytes)); kv("compq_descriptor_bytes", u(r.comp_desc_bytes)); kv("compq_end_pad_bytes", u(r.comp_pad_bytes));
    kv("fact_bytes", u(r.fact_bytes)); kv("total_bytes", u(r.total_bytes)); kv("fits_7_5_gib", r.fits_7_5 ? "1" : "0");
    kv("pool_addrs", u(po.pool_addrs)); kv("peak_addresses", u(r.peak_addresses)); kv("max_nvec", u(r.max_nvec)); kv("peak_fits_pool", r.peak_addresses <= po.pool_addrs ? "1" : "0");
    kv("alloc_policy", po.alloc_policy == PlanOptions::FIRST_FIT ? "first-fit" : po.alloc_policy == PlanOptions::NEXT_FIT ? "next-fit" : "earliest-freed"); kv("merge_alpha", std::to_string(po.merge_alpha)); kv("merged", u(r.merged)); kv("closure_fill", u(r.closure_fill)); kv("stored_elements", u(r.stored_elements)); kv("inflow_beats", u(r.inflow_beats)); kv("pool_allocation", r.virtual_pool ? "virtual" : "real"); kv("policy_used", r.policy_used); kv("policy_failure", r.policy_failure.empty() ? "-" : r.policy_failure); kv("pool_failure", r.pool_failure.empty() ? "-" : r.pool_failure);
    kv("same_group_beats", u(r.same_group_beats)); kv("total_beats", u(r.total_beats)); kv("same_group_share", d(r.total_beats ? double(r.same_group_beats) / r.total_beats : 0.0));
    kv("static_ok", r.static_ok ? "1" : "0"); kv("deadlock", r.deadlock ? "1" : "0"); kv("static_violations", u(r.static_violations)); kv("static_fact_reads_after_write", u(r.static_fact_reads_after_write)); kv("static_first_message", r.static_first_message.empty() ? "-" : r.static_first_message);
    kv("final_ld", u(r.final_ld)); kv("final_st", u(r.final_st)); kv("final_cp", u(r.final_cp)); kv("final_dg", u(r.final_dg)); kv("final_sr", u(r.final_sr)); kv("isa_version", "0.2");
    kv("t_read_s", d(pre.t_read)); kv("t_match_s", d(pre.t_match)); kv("t_order_s", d(pre.t_order)); kv("t_fill_s", d(pre.t_fill)); kv("t_plan_s", d(pre.t_plan)); kv("t_planner_s", d(r.seconds));
    FILE* f = std::fopen((out + "/plan_report.txt").c_str(), "w"); if (f) { std::fputs(report.c_str(), f); std::fclose(f); }
    std::printf("planner: shapes %llu (HiSLU %llu, packs %llu, PIVCHK segments %llu) groups %llu targets %llu; MEMQ %llu B COMPQ %llu B DIAGQ %llu B FACT %llu B total %.3f GiB (%s 7.5 GiB); peak %llu addrs (%s %u); pool %s; same-group %.4f; static check %s%s; %.1fs\n",
                (unsigned long long)r.supernodes, (unsigned long long)r.supernodes_hislu, (unsigned long long)r.packs, (unsigned long long)r.pivchks, (unsigned long long)r.groups, (unsigned long long)r.targets,
                (unsigned long long)r.mem_bytes, (unsigned long long)r.comp_bytes, (unsigned long long)r.diag_bytes, (unsigned long long)r.fact_bytes, r.total_bytes / 1073741824.0, r.fits_7_5 ? "<=" : ">", (unsigned long long)r.peak_addresses,
                r.peak_addresses <= po.pool_addrs ? "<=" : ">", po.pool_addrs, r.virtual_pool ? "virtual (estimate only)" : "real", r.total_beats ? double(r.same_group_beats) / r.total_beats : 0.0,
                r.static_ok ? "ok" : "FAILED", r.deadlock ? " (deadlock)" : "", r.seconds);
    if (!r.static_ok) { std::fprintf(stderr, "static check: %s\n", r.static_first_message.c_str()); return 5; }
    return 0;
}
