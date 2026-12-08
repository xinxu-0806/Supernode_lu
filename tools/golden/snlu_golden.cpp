// snlu_golden — runs the golden on the files written by snlu_plan and evaluates the result in FP64.
// Usage: snlu_golden --dir DIR --mtx FILE [--image fact_board.bin] [--name NAME] [--no-substitution] [--scalar] [--schedule 0|1] [--dense-limit N] [--write-result]
// Output: DIR/golden_report.txt (key=value), DIR/golden_pivots.csv, DIR/result.bin (with --write-result). Exit: 0 ok, 1 error, 6 golden failed / refinement not reached.
#include "check.h"
#include "golden.h"
#include "mm_reader.h"
#include "ordering/worker_pool.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <cstring>

static bool read_file(const std::string& p, std::vector<uint8_t>& v) {
    FILE* f = std::fopen(p.c_str(), "rb"); if (!f) return false;
    std::fseek(f, 0, SEEK_END); long long sz = std::ftell(f); std::fseek(f, 0, SEEK_SET); v.resize(sz);
    size_t got = std::fread(v.data(), 1, v.size(), f); std::fclose(f); return got == v.size();
}
int main(int argc, char** argv) {
    std::string dir, mtx, name, image_path, modes = "b"; bool substitution = true, write_result = false, gmres_always = false, rhs_alt = false; golden::Options opt; uint32_t dense_limit = 2500;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--dir" && i + 1 < argc) dir = argv[++i];
        else if (a == "--mtx" && i + 1 < argc) mtx = argv[++i];
        else if (a == "--name" && i + 1 < argc) name = argv[++i];
        else if (a == "--no-substitution") substitution = false;
        else if (a == "--scalar") opt.scalar = true;
        else if (a == "--schedule" && i + 1 < argc) opt.schedule = std::atoi(argv[++i]);
        else if (a == "--dense-limit" && i + 1 < argc) dense_limit = std::atoi(argv[++i]);
        else if (a == "--write-result") write_result = true;
        else if (a == "--image" && i + 1 < argc) image_path = argv[++i];   // board result (host_m0 --out: fact_board.bin): compared with the golden bit by bit and refined instead of it
        else if (a == "--pivot-modes" && i + 1 < argc) modes = argv[++i];
        else if (a == "--gmres-always") gmres_always = true;
        else if (a == "--rhs-alt") rhs_alt = true;
        else if (a == "--factor-noop") { opt.factor_noop = true; substitution = false; }   // shell test: FACTOR is a no-op; writes result.bin and skips the checks
        else { std::fprintf(stderr, "unknown or incomplete argument: %s\n", argv[i]); return 1; }
    }
    if (dir.empty() || mtx.empty()) { std::fprintf(stderr, "usage: snlu_golden --dir DIR --mtx FILE [--name NAME] [--no-substitution] [--scalar] [--schedule 0|1] [--dense-limit N] [--write-result]\n"); return 1; }
    if (name.empty()) name = mtx;
    std::vector<uint8_t> board; if (!image_path.empty() && !read_file(image_path, board)) { std::fprintf(stderr, "cannot read %s\n", image_path.c_str()); return 1; }
    std::vector<uint8_t> memq, compq, diagq, fact; check::Structure st; check::Precond pc; isa::Regs regs;
    if (!read_file(dir + "/memq.bin", memq) || !read_file(dir + "/compq.bin", compq) || !read_file(dir + "/diagq.bin", diagq) || !read_file(dir + "/fact.bin", fact) || !st.load(dir + "/structure.bin") || !pc.load(dir + "/precond.bin") || !regs.load(dir + "/isa_regs.txt")) { std::fprintf(stderr, "cannot read the ISA_v0.1 planner files in %s (fact.bin missing for a virtual-pool plan?)\n", dir.c_str()); return 1; }
    opt.ring_depth = regs.inv_ring_depth; opt.pool_group_addrs = regs.pool_group_addrs;
    SparseMatrix A; MmInfo info; if (read_matrix_market(mtx.c_str(), A, info, false) != MM_OK) { std::fprintf(stderr, "cannot read %s\n", mtx.c_str()); return 1; }
    std::string report; auto kv = [&](const std::string& k, const std::string& v) { report += k + "=" + v + "\n"; };
    auto d = [](double v) { char b[64]; std::snprintf(b, sizeof b, "%.6e", v); return std::string(b); };
    auto u = [](unsigned long long v) { return std::to_string(v); };
    kv("matrix", name); kv("rhs", rhs_alt ? "A*v (v_i = 1 + (i mod 10)/10)" : "A*1"); kv("n", u(st.n)); kv("shapes", u(st.T)); kv("unit_segments", u(st.units.size())); kv("ring_depth", u(regs.inv_ring_depth));
    int rc = 0;
    // zero-pivot modes: a = exact +-0 replaced by +-1e-13; b = exact +-0 replaced by +-sqrt(eps32) max|M| (default since 2026-11-29); c = |p| < sqrt(eps32) max|M| replaced
    double maxM = 0; { const float* fv = reinterpret_cast<const float*>(fact.data()); for (size_t q = 0; q < fact.size() / 4; ++q) maxM = std::max(maxM, (double)std::fabs(fv[q])); }
    const float rel_floor = float(std::sqrt(std::ldexp(1.0, -23)) * maxM);
    kv("max_M", d(maxM)); kv("rel_floor", d(rel_floor));
    for (char mode : modes) {
        if (mode == ',') continue;
        const std::string mp = std::string(1, mode) + "_";   // keys a_inv_*, b_inv_*, c_inv_* (b = default, DECISIONS 2026-11-29)
        opt.pivot_threshold = mode == 'c'; opt.pivot_floor = mode == 'a' ? 1e-13f : rel_floor;
    for (int variant = 0; variant < (substitution ? 2 : 1); ++variant) {
        const std::string tag = mp + (variant == 0 ? "inv" : "sub"); opt.substitution = variant == 1;
        auto t0 = std::chrono::steady_clock::now();
        golden::Result g = golden::run(reinterpret_cast<const uint32_t*>(memq.data()), memq.size() / 4, reinterpret_cast<const uint32_t*>(compq.data()), compq.size() / 4, reinterpret_cast<const uint32_t*>(diagq.data()), diagq.size() / 4, fact.data(), fact.size(), opt);
        std::sort(g.pivots.begin(), g.pivots.end(), [](const golden::ZeroPivot& a, const golden::ZeroPivot& b) { return a.column < b.column; });   // LOG order depends on the queue interleaving (PIVCHK in MEMQ)
        const double t_run = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        kv(tag + "_golden_ok", g.ok ? "1" : "0"); kv(tag + "_golden_status", u(g.status)); kv(tag + "_golden_error", g.error.empty() ? "-" : g.error);
        kv(tag + "_counters", u(g.ld) + "/" + u(g.st) + "/" + u(g.cp) + "/" + u(g.dg) + "/" + u(g.sr)); kv(tag + "_pivchks", u(g.pivchks)); kv(tag + "_srcbuf_groups", u(g.srcbuf_groups)); kv(tag + "_array_beats", u(g.array_beats)); kv(tag + "_nonfinite", u(g.nonfinite)); kv(tag + "_zero_pivots", u(g.pivots.size())); kv(tag + "_t_golden_s", d(t_run));
        if (variant == 0 && mode == modes[0]) {
            FILE* f = std::fopen((dir + "/golden_pivots.csv").c_str(), "w"); if (f) { std::fprintf(f, "column,kind\n"); for (auto& p : g.pivots) std::fprintf(f, "%u,%u\n", p.column, p.kind); std::fclose(f); }
            if (write_result && g.ok) { FILE* r = std::fopen((dir + "/result.bin").c_str(), "wb"); if (r) { std::fwrite(g.image.data(), 1, g.image.size(), r); std::fclose(r); } }
        }
        std::printf("%s [%s]: golden %s, %llu array beats, %zu zero pivots, %llu non-finite, %.1fs\n", name.c_str(), tag.c_str(), g.ok ? "ok" : ("FAILED: " + g.error).c_str(), (unsigned long long)g.array_beats, g.pivots.size(), (unsigned long long)g.nonfinite, t_run);
        if (!g.ok) { rc = 6; continue; }
        if (opt.factor_noop) { FILE* r = std::fopen((dir + "/result_noop.bin").c_str(), "wb"); if (r) { std::fwrite(g.image.data(), 1, g.image.size(), r); std::fclose(r); } break; }
        t0 = std::chrono::steady_clock::now();
        const uint8_t* img = g.image.data();
        if (!board.empty()) {   // the board's image: equal to the golden byte for byte (the first 64-byte beat that differs otherwise), and the one that is refined
            size_t first = ~size_t(0); const size_t nb = std::min(board.size(), g.image.size());
            for (size_t q = 0; q < nb && first == ~size_t(0); q += 64) if (std::memcmp(&board[q], &g.image[q], std::min<size_t>(64, nb - q))) first = q / 64;
            const bool eq = board.size() >= g.image.size() && first == ~size_t(0);
            kv(tag + "_board_equal_golden", eq ? "1" : "0"); if (!eq) kv(tag + "_board_first_diff_beat", first == ~size_t(0) ? "size" : u(first));
            std::printf("%s [%s]: board image %s the golden\n", name.c_str(), tag.c_str(), eq ? "equal to" : "DIFFERS from"); if (!eq) rc = 7;
            if (board.size() >= g.image.size()) img = board.data();
        }
        check::Report r = check::evaluate(A, st, pc, img, fact.data(), dense_limit, 10, gmres_always, rhs_alt);
        const double t_chk = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        kv(tag + "_norm_M", d(r.norm_M)); kv(tag + "_missing_diag", u(r.missing_diag)); kv(tag + "_nonfinite_values", u(r.nonfinite_values)); kv(tag + "_factor_err_probe", d(r.factor_err_probe));
        kv(tag + "_dense_done", r.dense_done ? "1" : "0"); if (r.dense_done) { kv(tag + "_dense_recon", d(r.dense_recon)); kv(tag + "_dense_vs_fp64_lu", d(r.dense_vs_ref)); }
        kv(tag + "_rhs", r.rhs_used); kv(tag + "_final_pass", (r.pass || r.gm_pass) ? "1" : "0"); kv(tag + "_res0", d(r.res0)); kv(tag + "_res_final", d(r.res_final)); kv(tag + "_refine_iterations", std::to_string(r.iterations)); kv(tag + "_refine_pass", r.pass ? "1" : "0"); kv(tag + "_x_err_inf", d(r.x_err_inf));
        { std::string h; for (double x : r.res) h += (h.empty() ? "" : ";") + d(x); kv(tag + "_res_history", h); }
        kv(tag + "_gm_ran", r.gm_ran ? "1" : "0");
        if (r.gm_ran) { kv(tag + "_gm_outer", std::to_string(r.gm_outer)); kv(tag + "_gm_inner", u(r.gm_inner)); kv(tag + "_gm_res_final", d(r.gm_res_final)); kv(tag + "_gm_pass", r.gm_pass ? "1" : "0");
                        std::string h; for (double x : r.gm_res) h += (h.empty() ? "" : ";") + d(x); kv(tag + "_gm_res_history", h); }
        kv(tag + "_u_diag_min", d(r.u_diag_min)); kv(tag + "_u_diag_max", d(r.u_diag_max)); kv(tag + "_max_L", d(r.max_L)); kv(tag + "_max_U", d(r.max_U)); kv(tag + "_max_M", d(r.max_M));
        kv(tag + "_max_A", d(r.max_A)); kv(tag + "_norm_1TA", d(r.norm_1TA)); kv(tag + "_norm_A1", d(r.norm_A1)); kv(tag + "_norm_A", d(r.norm_A)); kv(tag + "_first_overflow", r.first_overflow);
        kv(tag + "_t_check_s", d(t_chk));
        std::printf("%s [%s]: factor error (probe) %.3e%s; residual %.3e -> %.3e, refinement steps %d (%s)\n", name.c_str(), tag.c_str(), r.factor_err_probe,
                    r.dense_done ? (" dense recon " + d(r.dense_recon) + " vs fp64 LU " + d(r.dense_vs_ref)).c_str() : "", r.res0, r.res_final, r.iterations, r.pass ? "residual <= 1e-8" : "NOT reached in 10");
        if (!r.pass && !r.gm_pass && rc == 0) rc = 6;
    }
    }
    FILE* f = std::fopen((dir + "/golden_report.txt").c_str(), "w"); if (f) { std::fputs(report.c_str(), f); std::fclose(f); }
    return rc;
}
