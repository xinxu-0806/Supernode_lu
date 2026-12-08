// snlu_cycles — cycle model driver. Usage: snlu_cycles --dir DIR [--name N] [--cfg FILE] [--deferred]
// Reads DIR/memq.bin, compq.bin, diagq.bin (ISA_v0.1) and target_ids.bin, writes DIR/cycle_report.txt (key=value). Exit 0 ok, 1 error.
#include "cyclemodel.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
static bool rd(const std::string& p, std::vector<uint32_t>& v) { FILE* f = fopen(p.c_str(), "rb"); if (!f) return false; fseek(f, 0, SEEK_END); long s = ftell(f); fseek(f, 0, SEEK_SET); v.resize(s / 4); size_t g = fread(v.data(), 4, v.size(), f); fclose(f); return g == v.size(); }
int main(int argc, char** argv) {
    std::string dir, name, cfg; bool deferred = false;
    for (int i = 1; i < argc; ++i) { std::string a = argv[i];
        if (a == "--dir" && i + 1 < argc) dir = argv[++i]; else if (a == "--name" && i + 1 < argc) name = argv[++i]; else if (a == "--cfg" && i + 1 < argc) cfg = argv[++i]; else if (a == "--deferred") deferred = true;
        else { fprintf(stderr, "bad argument %s\n", argv[i]); return 1; } }
    if (dir.empty()) { fprintf(stderr, "usage: snlu_cycles --dir DIR [--name N] [--cfg FILE] [--deferred]\n"); return 1; }
    cyc::Params p; std::string err; if (!cfg.empty() && !p.load(cfg, err)) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
    std::vector<uint32_t> m, c, dq; if (!rd(dir + "/memq.bin", m) || !rd(dir + "/compq.bin", c) || !rd(dir + "/diagq.bin", dq)) { fprintf(stderr, "cannot read the ISA_v0.1 streams in %s\n", dir.c_str()); return 1; }
    std::vector<uint32_t> ids; const bool have_ids = rd(dir + "/target_ids.bin", ids);
    cyc::Result r = cyc::run(m.data(), m.size(), c.data(), c.size(), dq.data(), dq.size(), p, deferred, have_ids ? ids.data() : nullptr, ids.size());
    if (!r.ok) { fprintf(stderr, "cycle model failed: %s\n", r.error.c_str()); return 1; }
    std::string o; auto kv = [&](const std::string& k, const std::string& v) { o += k + "=" + v + "\n"; }; auto u = [](unsigned long long v) { return std::to_string(v); };
    auto d = [](double v) { char b[64]; snprintf(b, sizeof b, "%.6g", v); return std::string(b); };
    kv("matrix", name.empty() ? dir : name); kv("loads", u(r.loads)); kv("stores", u(r.stores)); kv("factors", u(r.factors)); kv("diags", u(r.diags)); kv("pivchks", u(r.pivchks)); kv("groups", u(r.groups)); kv("targets", u(r.targets)); kv("arms", u(r.arms)); kv("lb_cpath", u(r.lb_cpath)); kv("lb_diag", u(r.lb_diag)); kv("lb_array", u(r.lb_array)); kv("lb_mem", u(r.lb_mem)); kv("lb_unmatched", u(r.lb_unmatched));
    kv("inflow_beats", u(r.inflow_beats)); kv("same_group_beats", u(r.same_group_beats)); kv("preload_vectors", u(r.preload_vectors)); kv("update_macs", d(r.update_macs)); kv("panel_macs", d(r.panel_macs));
    auto dump = [&](const char* mode, const std::vector<cyc::Run>& v) {
        for (auto& x : v) { std::string k = std::string(mode) + ".o" + std::to_string(x.o_op) + ".d" + std::to_string(x.dec_wpc);
            kv(k + ".total", u(x.b.total)); kv(k + ".comp_end", u(x.comp_end)); kv(k + ".mem_end", u(x.mem_end)); kv(k + ".diag_busy", u(x.diag_busy)); kv(k + ".diag_wait_cp", u(x.diag_wait_cp)); kv(k + ".diag_wait_ld", u(x.diag_wait_ld)); kv(k + ".diag_wait_other", u(x.diag_wait_other)); kv(k + ".diag_end", u(x.diag_end)); kv(k + ".time_ms", d(x.b.total / (p.freq_mhz * 1e3))); kv(k + ".util", d(r.array_util(x)));
            kv(k + ".apply_inflow", u(x.b.apply_inflow)); kv(k + ".same_group_extra", u(x.b.same_group_extra)); kv(k + ".preload_stall", u(x.b.preload_stall)); kv(k + ".factor_diag", u(x.b.factor_diag)); kv(k + ".factor_panel", u(x.b.factor_panel));
            kv(k + ".drains", u(x.b.drains)); kv(k + ".diag_port", u(x.b.diag_port)); kv(k + ".o_op_cycles", u(x.b.o_op)); kv(k + ".o_op_trsm", u(x.b.o_op_trsm)); kv(k + ".o_op_group", u(x.b.o_op_group)); kv(k + ".o_tgt", u(x.b.o_tgt)); kv(k + ".preload_trsm", u(x.b.preload_trsm)); kv(k + ".mem_wait", u(x.b.mem_wait)); kv(k + ".fetch_stall", u(x.b.fetch_stall)); kv(k + ".decode_stall", u(x.b.decode_stall)); kv(k + ".tail", u(x.b.tail)); kv(k + ".mem_busy", u(x.mem_busy)); }
    };
    dump("early", r.early); dump("deferred", r.deferred); kv("params", "see cfg"); 
    FILE* f = fopen((dir + "/cycle_report.txt").c_str(), "w"); if (f) { fputs(o.c_str(), f); fclose(f); }
    for (auto& x : r.early) if (x.o_op == p.base_O_op && x.dec_wpc == p.base_dec_wpc) printf("early (O_op %u, DEC_WPC %u): %llu cycles = %.3f ms @%.0f MHz, util %.4f, same-group extra %llu, preload stall %llu, mem wait %llu, decode %llu, fetch %llu\n", x.o_op, x.dec_wpc, (unsigned long long)x.b.total, x.b.total / (p.freq_mhz * 1e3), p.freq_mhz, r.array_util(x), (unsigned long long)x.b.same_group_extra, (unsigned long long)x.b.preload_stall, (unsigned long long)x.b.mem_wait, (unsigned long long)x.b.decode_stall, (unsigned long long)x.b.fetch_stall);
    for (auto& x : r.deferred) if (x.o_op == p.base_O_op && x.dec_wpc == p.base_dec_wpc) printf("deferred (O_op %u, DEC_WPC %u): %llu cycles = %.3f ms\n", x.o_op, x.dec_wpc, (unsigned long long)x.b.total, x.b.total / (p.freq_mhz * 1e3));
    return 0;
}
