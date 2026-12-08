// snlu_explore — experiment driver: one preprocessing, many planner configurations, each followed by the cycle model on the in-memory streams.
// Usage: snlu_explore --mtx FILE --name NAME --out FILE [--alphas -1,0,0.25,0.5,1,2] [--policies next,first,earliest] [--rings 8 (INV_RING_DEPTH list)] [--windows 0 (interleave windows)] [--orders 0 (0 naive, 1 by level, 2 by level in blocks)] [--interleave-lat 68] [--cfg cyclemodel.cfg]
//                     [--deferred] [--pool N] [--no-static] [--unit-run N (PIVCHK runs, default 16)] [--no-unit-batch]
// One block of key=value lines per configuration is appended to --out:  config=<alpha>/<policy>/r<ring>[/...], planner statistics, cycle model totals and breakdowns (ISA_v0.1 streams).
#include "preprocess.h"
#include "cyclemodel.h"
#include "ordering/worker_pool.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>

static std::vector<std::string> split(const std::string& s) { std::vector<std::string> r; std::stringstream ss(s); std::string t; while (std::getline(ss, t, ',')) r.push_back(t); return r; }
int main(int argc, char** argv) {
    if (argc == 2 && std::strcmp(argv[1], "--hislu-nd-worker") == 0) return metis_worker_main();
    std::string mtx, name, out, cfg, alphas = "1", policies = "next", rings = "8", windows = "0", orders = "4"; uint32_t ilat = 68; bool deferred = false, no_static = false, siblings = false, unit_batch = true; uint32_t pool = 294912, unit_run = 16, sb_vecs = 4096, sb_policy = 0; int32_t store_lead = -1;
    for (int i = 1; i < argc; ++i) { std::string a = argv[i];
        if (a == "--mtx" && i + 1 < argc) mtx = argv[++i]; else if (a == "--name" && i + 1 < argc) name = argv[++i]; else if (a == "--out" && i + 1 < argc) out = argv[++i];
        else if (a == "--alphas" && i + 1 < argc) alphas = argv[++i]; else if (a == "--policies" && i + 1 < argc) policies = argv[++i]; else if (a == "--cfg" && i + 1 < argc) cfg = argv[++i]; else if (a == "--store-lead" && i + 1 < argc) store_lead = std::atoi(argv[++i]);
        else if (a == "--deferred") deferred = true; else if (a == "--siblings") siblings = true; else if (a == "--unit-batch") unit_batch = true; else if (a == "--no-unit-batch") unit_batch = false; else if (a == "--rings" && i + 1 < argc) rings = argv[++i]; else if (a == "--windows" && i + 1 < argc) windows = argv[++i]; else if (a == "--orders" && i + 1 < argc) orders = argv[++i]; else if (a == "--interleave-lat" && i + 1 < argc) ilat = atoi(argv[++i]); else if (a == "--unit-run" && i + 1 < argc) unit_run = atoi(argv[++i]); else if (a == "--no-static") no_static = true; else if (a == "--pool" && i + 1 < argc) pool = atoi(argv[++i]); else if (a == "--sb-vecs" && i + 1 < argc) sb_vecs = atoi(argv[++i]); else if (a == "--sb-policy" && i + 1 < argc) sb_policy = atoi(argv[++i]);
        else { fprintf(stderr, "bad argument %s\n", argv[i]); return 1; } }
    if (mtx.empty() || out.empty()) { fprintf(stderr, "usage: snlu_explore --mtx F --name N --out FILE [--alphas ..] [--policies ..] [--cfg F] [--deferred] [--no-static]\n"); return 1; }
    cyc::Params cp; std::string err; if (!cfg.empty() && !cp.load(cfg, err)) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
    Preprocessed pre; PreOptions pro; pro.want_entries = false;
    int rc = preprocess_matrix(mtx, pro, pre); if (rc) { fprintf(stderr, "%s: %s\n", name.c_str(), pre.status_text.c_str()); return rc; }
    FILE* f = fopen(out.c_str(), "a"); if (!f) return 1;
    for (const std::string& os_ : split(orders)) for (const std::string& ws : split(windows)) for (const std::string& rs : split(rings)) for (const std::string& pol : split(policies)) for (const std::string& as : split(alphas)) {
        PlanOptions po; po.ring_depth = atoi(rs.c_str()); po.interleave_window = atoi(ws.c_str()); po.interleave_lat = ilat; po.order_mode = atoi(os_.c_str()); po.pool_addrs = pool; po.merge_alpha = as == "inf" ? 1e300 : atof(as.c_str()); po.run_static_check = !no_static; po.merge_siblings = siblings; po.unit_btf_batch = unit_batch; po.unit_run_min = unit_run; po.sb_vecs = sb_vecs; po.sb_policy = sb_policy; po.store_lead = store_lead;
        po.alloc_policy = pol == "first" ? PlanOptions::FIRST_FIT : pol == "earliest" ? PlanOptions::EARLIEST_FREED : PlanOptions::NEXT_FIT;
        PlanInput in; in.n = pre.A.n; in.sym = pre.sym.get(); in.plan = &pre.plan; in.btf_bounds = pre.bounds;
        PlanArtifacts art; PlanReport r = run_planner(in, po, &art);
        cyc::Result cr = cyc::run(art.memq.data(), art.memq.size(), art.compq.data(), art.compq.size(), art.diagq.data(), art.diagq.size(), cp, deferred, art.target_ids.data(), art.target_ids.size());
        std::ostringstream o; auto kv = [&](const std::string& k, const std::string& v) { o << k << '=' << v << '\n'; }; auto u = [](unsigned long long v) { return std::to_string(v); };
        auto d = [](double v) { char b[64]; snprintf(b, sizeof b, "%.6g", v); return std::string(b); };
        kv("matrix", name); kv("config", as + "/" + pol + "/r" + rs + "/i" + ws + "/o" + os_ + (siblings ? "/siblings" : "") + (unit_batch ? "/unit-batch" + std::to_string(unit_run) : "")); kv("ring_depth", rs); kv("interleave_window", ws); kv("hoisted", u(r.hoisted)); kv("order_mode", os_); kv("levels", u(r.levels)); kv("order_blocks", u(r.order_blocks)); kv("order_block_frac", std::to_string(r.order_block_frac)); kv("virtual_aliased", r.virtual_aliased ? "1" : "0"); kv("pool_fit", r.pool_fit ? "1" : "0"); kv("cp_waits_comp", u(r.cp_waits_comp)); kv("sb_enabled", u(r.sb_enabled)); kv("sb_off_big", u(r.sb_off_big)); kv("sb_off_busy", u(r.sb_off_busy)); kv("sb_beats", u(r.sb_beats)); kv("pool_src_beats", u(r.pool_src_beats)); kv("alpha", as); kv("policy", pol); kv("pool_allocation", r.virtual_pool ? "virtual" : "real"); kv("policy_used", r.policy_used); kv("policy_failure", r.policy_failure.empty() ? "-" : r.policy_failure); kv("pool_failure", r.pool_failure.empty() ? "-" : r.pool_failure);
        kv("supernodes_hislu", u(r.supernodes_hislu)); kv("supernodes", u(r.supernodes)); kv("merged", u(r.merged)); kv("factors", u(r.factors_after)); kv("groups", u(r.groups)); kv("targets", u(r.targets));
        kv("stored_elements", u(r.stored_elements)); kv("closure_fill", u(r.closure_fill)); kv("stored_elements_premerge", u(r.stored_elements_premerge)); kv("merged_siblings", u(r.merged_siblings)); kv("unit_blocks", u(r.unit_blocks)); kv("btf_blocks_size1", u(r.blocks_size1)); kv("n", u(r.n)); kv("closure_sources", u(r.closure_sources)); kv("inflow_beats", u(r.inflow_beats)); kv("peak_addresses", u(r.peak_addresses)); kv("fact_bytes", u(r.fact_bytes)); kv("memq_bytes", u(r.mem_bytes)); kv("compq_bytes", u(r.comp_bytes)); kv("diagq_bytes", u(r.diag_bytes)); kv("pivchks", u(r.pivchks)); kv("total_bytes", u(r.total_bytes));
        kv("static_ok", no_static ? "skipped" : (r.static_ok ? "1" : "0")); kv("planner_s", d(r.seconds));
        if (!cr.ok) kv("cycle_error", cr.error);
        else {
            kv("same_group_beats", u(cr.same_group_beats)); kv("lb_cpath", u(cr.lb_cpath)); kv("lb_diag", u(cr.lb_diag)); kv("lb_array", u(cr.lb_array)); kv("lb_mem", u(cr.lb_mem)); kv("lb_unmatched", u(cr.lb_unmatched)); kv("update_macs", d(cr.update_macs)); kv("panel_macs", d(cr.panel_macs));
            const char* th[3] = {"4k", "16k", "64k"}; for (int q = 0; q < 3; ++q) { kv(std::string("inflow_src_le_") + th[q], u(cr.inflow_by_src[q])); kv(std::string("same_src_le_") + th[q], u(cr.same_by_src[q])); }
            auto dump = [&](const std::string& mode, const std::vector<cyc::Run>& v) {
                for (auto& x : v) { std::string k = (x.h3 ? std::string("deferred3.") + x.var.label() : mode) + (x.window ? ".w" + std::to_string(x.window) : std::string()) + (x.prefetch ? ".n" + std::to_string(x.prefetch) + "m" + std::to_string(x.inflight) : std::string()) + ".o" + std::to_string(x.o_op) + ".d" + std::to_string(x.dec_wpc) + ((x.var == cyc::Variant() || x.h3) ? "" : "." + x.var.label());
                    kv(k + ".total", u(x.b.total)); kv(k + ".util", d(cr.array_util(x))); kv(k + ".apply_inflow", u(x.b.apply_inflow)); kv(k + ".same_group_extra", u(x.b.same_group_extra)); kv(k + ".preload_stall", u(x.b.preload_stall));
                    kv(k + ".factor_diag", u(x.b.factor_diag)); kv(k + ".factor_panel", u(x.b.factor_panel)); kv(k + ".drains", u(x.b.drains)); kv(k + ".diag_port", u(x.b.diag_port)); kv(k + ".o_op_cycles", u(x.b.o_op)); kv(k + ".o_op_trsm", u(x.b.o_op_trsm)); kv(k + ".o_op_group", u(x.b.o_op_group)); kv(k + ".o_tgt", u(x.b.o_tgt)); kv(k + ".preload_trsm", u(x.b.preload_trsm)); kv(k + ".mem_wait", u(x.b.mem_wait));
                    kv(k + ".fetch_stall", u(x.b.fetch_stall)); kv(k + ".decode_stall", u(x.b.decode_stall)); kv(k + ".hbm_stall", u(x.b.hbm_stall)); kv(k + ".tail", u(x.b.tail)); kv(k + ".mem_busy", u(x.mem_busy));
                    kv(k + ".hbm_read_bytes", u(x.hbm_read_bytes)); kv(k + ".onchip_peak", u(x.onchip_peak_addrs)); kv(k + ".max_shape", u(x.max_shape_addrs)); }
            };
            dump("early", cr.early); dump("deferred", cr.deferred);
            for (auto& hy : cr.hybrid) { const std::string k = "hybrid." + hy.var.label() + ".n" + std::to_string(hy.N) + "m" + std::to_string(hy.M);
                kv(k + ".deferred_owners", u(hy.deferred_owners)); kv(k + ".owners", u(hy.owners)); kv(k + ".peak_all_early", u(hy.peak_all_early)); kv(k + ".peak", u(hy.peak)); kv(k + ".fits", hy.fits ? "1" : "0");
                kv(k + ".total", u(hy.run.b.total)); kv(k + ".total_no_deferral", u(hy.run0.b.total)); kv(k + ".hbm_stall", u(hy.run.b.hbm_stall)); kv(k + ".hbm_read_bytes", u(hy.run.hbm_read_bytes)); kv(k + ".apply_inflow", u(hy.run.b.apply_inflow));
                kv(k + ".same_group_extra", u(hy.run.b.same_group_extra)); kv(k + ".factor_diag", u(hy.run.b.factor_diag)); kv(k + ".drains", u(hy.run.b.drains)); kv(k + ".mem_wait", u(hy.run.b.mem_wait)); kv(k + ".tail", u(hy.run.b.tail)); }
        }
        o << "---\n"; fputs(o.str().c_str(), f); fflush(f);
        printf("%s %s/%s: supernodes %llu stored %llu beats %llu peak %llu %s early(o0,d4) %llu\n", name.c_str(), as.c_str(), pol.c_str(), (unsigned long long)r.supernodes, (unsigned long long)r.stored_elements, (unsigned long long)r.inflow_beats, (unsigned long long)r.peak_addresses, r.virtual_pool ? "virtual" : "real", cr.ok && !cr.early.empty() ? (unsigned long long)cr.early[0].b.total : 0ull);
    }
    fclose(f); return 0;
}
