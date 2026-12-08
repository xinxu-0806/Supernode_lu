// plan_stats — CPU-only driver: Matrix Market -> HiSLU preprocessing chain -> make_supernode_plan ->
// hislu_fpga_stats. Mirrors src/api/reusable_lu.cpp:164-184 of HiSLU without any CUDA.
// Usage: plan_stats --mtx FILE --out DIR [--widths 8,16,32 | --width W] [--ordering nd|amd] [--no-btf]
//                   [--dense-last [--dense-factor F]] [--drop-zeros] [--rowcomp [--rowcomp-max-work N]] [--speccheck] [--name NAME]
// --rowcomp adds row_compressed.txt / row_compressed_row.csv (V_row and APPLY segment statistics, Task 00b) per width.
// Preprocessing runs once; every width gets its own DIR/W<w>/ with the stats files. DIR/run_info.txt holds
// the matrix facts and the measured wall time of each phase on this machine.
// Width falls back to $HISLU_SUPERNODE_WIDTH. Exit status: 0 ok, 1 error, 3 skipped (e.g. complex),
// 4 skipped (nnz(L+U) exceeds HiSLU's 32-bit offsets).
#include "fpga_plan_stats.h"
#include "row_compressed_stats.h"
#include "spec_check.h"
#include "mm_reader.h"
#include "analysis/supernode/plan.h"
#include "analysis/symbolic.h"
#include "ordering/nested_dissection_ordering.h"
#include "ordering/worker_pool.h"
#include "preprocessing/matching.h"
#include "preprocessing/preprocessing.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <sstream>
#include <vector>
#include <sys/stat.h>

extern unsigned long long snlu_dense_moved;   // defined in the patched nested_dissection.cpp
namespace {
struct MatchingStorage {  // same shape as the struct in HiSLU's reusable_lu.cpp:98
    MatchingContext context{};
    unsigned *indices = nullptr, *ptr = nullptr;
    ~MatchingStorage() { matching_destroy(&context); free(indices); free(ptr); }
};
void mkdir_p(const std::string& path) {  // like mkdir -p
    for (size_t i = 1; i <= path.size(); ++i)
        if (i == path.size() || path[i] == '/') mkdir(path.substr(0, i).c_str(), 0755);
}
double seconds(std::chrono::steady_clock::time_point t) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count();
}
}

int main(int argc, char** argv) {
    // HiSLU's ordering code re-executes this binary as a METIS worker (worker_pool.cpp:37-39).
    if (argc == 2 && std::strcmp(argv[1], "--hislu-nd-worker") == 0) return metis_worker_main();
    const char *mtx = nullptr, *out = nullptr, *name = nullptr, *ordering = "nd";
    std::vector<int> widths;
    bool drop_zeros = false, no_btf = false, rowcomp = false, dense_last = false, speccheck = false;
    double dense_factor = 10.0;
    double rowcomp_max_work = 5e10;
    auto parse_widths = [&](const std::string& list) {
        std::stringstream ss(list); std::string t; widths.clear();
        while (std::getline(ss, t, ',')) widths.push_back(std::atoi(t.c_str()));
    };
    if (const char* w = std::getenv("HISLU_SUPERNODE_WIDTH")) parse_widths(w);
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--mtx" && i + 1 < argc) mtx = argv[++i];
        else if (a == "--out" && i + 1 < argc) out = argv[++i];
        else if ((a == "--width" || a == "--widths") && i + 1 < argc) parse_widths(argv[++i]);
        else if (a == "--ordering" && i + 1 < argc) ordering = argv[++i];
        else if (a == "--name" && i + 1 < argc) name = argv[++i];
        else if (a == "--drop-zeros") drop_zeros = true;
        else if (a == "--no-btf") no_btf = true;
        else if (a == "--rowcomp") rowcomp = true;
        else if (a == "--speccheck") speccheck = true;
        else if (a == "--dense-last") dense_last = true;
        else if (a == "--dense-factor" && i + 1 < argc) dense_factor = std::atof(argv[++i]);
        else if (a == "--rowcomp-max-work" && i + 1 < argc) rowcomp_max_work = std::atof(argv[++i]);
        else { std::fprintf(stderr, "unknown or incomplete argument: %s\n", argv[i]); return 1; }
    }
    bool widths_ok = !widths.empty();
    for (int w : widths) widths_ok = widths_ok && w >= 1 && w <= 512;
    if (!mtx || !out || !widths_ok || (std::strcmp(ordering, "nd") && std::strcmp(ordering, "amd"))) {
        std::fprintf(stderr, "usage: plan_stats --mtx FILE --out DIR [--widths 8,16,32|--width W (1..512)] [--ordering nd|amd] [--no-btf] [--drop-zeros] [--name NAME]\n");
        return 1;
    }
    const bool amd = !std::strcmp(ordering, "amd");
    if (amd) {  // pure AMD: no ND split (leaf size huge) and AMD for every region (patches/hislu/nested_dissection_force_amd.patch)
        setenv("HISLU_NESTED_LEAF_SIZE", "4000000000", 1);
        setenv("SNLU_FORCE_AMD", "1", 1);
    }
    if (no_btf) setenv("SNLU_NO_BTF", "1", 1);  // patches/hislu/nested_dissection_no_btf.patch
    if (dense_last) {  // patches/hislu/nested_dissection_dense_last.patch: rows/columns with > factor*sqrt(n) nonzeros go last
        setenv("SNLU_DENSE_LAST", "1", 1);
        char fb[32]; std::snprintf(fb, sizeof fb, "%g", dense_factor); setenv("SNLU_DENSE_FACTOR", fb, 1);
    }
    mkdir_p(out);
    const std::string outdir(out);
    std::string label = std::string(ordering) + (no_btf ? "-nobtf" : "") + (dense_last ? "-denselast" : "");
    std::stringstream info_txt;
    auto kv = [&](const char* k, const std::string& v) { info_txt << k << '=' << v << '\n'; };
    auto num = [](double v) { char b[64]; std::snprintf(b, sizeof b, "%.3f", v); return std::string(b); };
    int status = 0;
    try {
        auto t0 = std::chrono::steady_clock::now();
        SparseMatrix a; MmInfo info;
        MmStatus st = read_matrix_market(mtx, a, info, drop_zeros);
        kv("matrix", name ? name : mtx); kv("file", mtx); kv("ordering", label); kv("drop_zeros", drop_zeros ? "1" : "0");
        if (st != MM_OK) {
            std::fprintf(stderr, "%s: %s: %s\n", mtx, st == MM_SKIPPED ? "SKIPPED" : "ERROR", info.skip_reason.c_str());
            kv("status", std::string(st == MM_SKIPPED ? "skipped: " : "error: ") + info.skip_reason);
            status = st == MM_SKIPPED ? 3 : 1;
        } else {
            kv("n", std::to_string(a.n)); kv("nnz_A", std::to_string(info.nnz_A)); kv("file_entries", std::to_string(info.entries_in_file));
            kv("field_symmetry", info.field + "/" + info.symmetry); kv("pattern", info.pattern ? "1" : "0");
            kv("explicit_zeros_in_file", std::to_string(info.explicit_zeros)); kv("dropped_zeros", std::to_string(info.dropped_zeros));
            kv("duplicates", std::to_string(info.duplicates)); kv("t_read_s", num(seconds(t0)));
            std::printf("read %s: n=%u nnz_A=%llu (file entries %llu, %s/%s, explicit zeros %llu, dropped %llu, duplicates %llu) %.2fs\n", mtx, a.n,
                        info.nnz_A, info.entries_in_file, info.field.c_str(), info.symmetry.c_str(), info.explicit_zeros,
                        info.dropped_zeros, info.duplicates, seconds(t0));
            if (info.nnz_A >= (1ull << 31)) {
                std::fprintf(stderr, "nnz too large for HiSLU (int32)\n"); kv("status", "skipped: nnz(A) >= 2^31"); status = 4;
            } else {
                t0 = std::chrono::steady_clock::now();
                MatchingStorage m;
                int rc = match_pattern(a.view(), &m.context, &m.indices, &m.ptr);
                if (rc) {
                    std::fprintf(stderr, "match_pattern failed: status %d (-5 = structurally singular, -16 = numeric)\n", rc);
                    kv("status", "error: match_pattern status " + std::to_string(rc)); status = 1;
                } else {
                    kv("t_match_s", num(seconds(t0))); t0 = std::chrono::steady_clock::now();
                    std::vector<int> perm; std::vector<unsigned> boundaries; BtfOffDiagonal off;
                    btf_nd(a.n, m.ptr, m.indices, perm, boundaries);
                    reorder_btf_pattern(a.n, m.indices, m.ptr, perm, boundaries, off);
                    kv("btf_blocks", std::to_string(boundaries.size() - 1));
                    { unsigned best = 0; for (size_t b = 0; b + 1 < boundaries.size(); ++b) if (boundaries[b + 1] - boundaries[b] > boundaries[best + 1] - boundaries[best]) best = b;
                      kv("btf_largest_begin", std::to_string(boundaries[best])); kv("btf_largest_end", std::to_string(boundaries[best + 1])); } kv("dense_last_moved", std::to_string(snlu_dense_moved)); kv("t_order_s", num(seconds(t0)));
                    std::printf("ordering(%s) btf blocks=%zu %.2fs\n", label.c_str(), boundaries.size() - 1, seconds(t0)); t0 = std::chrono::steady_clock::now();
                    Symbolic_Matrix sym(a.n, std::cout, std::cerr);
                    sym.fill_in(m.indices, m.ptr);
                    kv("t_fill_s", num(seconds(t0)));
                    if (sym.sym_r_idx.size() != sym.nnz) {  // HiSLU keeps column offsets in 32 bits
                        std::fprintf(stderr, "nnz(L+U) = %zu exceeds HiSLU's 32-bit offsets\n", sym.sym_r_idx.size());
                        kv("status", "skipped: nnz(L+U) = " + std::to_string(sym.sym_r_idx.size()) + " exceeds 2^32"); status = 4;
                    } else {
                        kv("nnz_LU", std::to_string(sym.nnz));
                        std::printf("fill_in nnz(L+U)=%u %.2fs\n", sym.nnz, seconds(t0)); t0 = std::chrono::steady_clock::now();
                        sym.csr(false);
                        kv("t_csr_s", num(seconds(t0)));
                        for (int width : widths) {
                            t0 = std::chrono::steady_clock::now();
                            SupernodePlan plan = make_supernode_plan(sym, width);
                            const double t_plan = seconds(t0);
                            std::printf("W=%d plan: supernodes=%zu merged=%d max_width=%d %.2fs\n", width, plan.width.size(), plan.merged, plan.max_width, t_plan);
                            char dirbuf[1024]; std::snprintf(dirbuf, sizeof dirbuf, "%s/W%d", out, width); mkdir(dirbuf, 0755);
                            FpgaStatsMeta meta;
                            meta.matrix = name ? name : mtx; meta.ordering = label; meta.width = width;
                            meta.nnz_A = (long long)info.nnz_A; meta.nnz_LU = (long long)sym.nnz;
                            meta.note = std::string(drop_zeros ? "dropzeros;" : "") + (info.pattern ? "values=pattern(1.0)" : "");
                            if (meta.note.empty()) meta.note = "-";
                            t0 = std::chrono::steady_clock::now();
                            hislu_fpga_stats(plan, hislu_nested_node_to_region(), hislu_nested_regions(), dirbuf, meta);
                            if (speccheck) {
                                SpecCheckMeta sm; sm.matrix = meta.matrix; sm.ordering = label; sm.width = width; sm.max_work = rowcomp_max_work;
                                auto t1 = std::chrono::steady_clock::now();
                                SpecCheckResult sr = hislu_spec_check(plan, sym, dirbuf, sm);
                                kv(("t_speccheck_s_W" + std::to_string(width)).c_str(), num(seconds(t1)));
                                kv(("speccheck_W" + std::to_string(width)).c_str(), sr.done ? "done" : "aborted(max_work)");
                                std::printf("W=%d spec-check: pairs=%llu arms=%llu+%llu violations=%llu %s %.2fs\n", width, sr.pairs, sr.arms_v, sr.arms_h,
                                            sr.v_stream_not_in_target + sr.v_hres_not_stream_prefix + sr.v_hstream_derivation + sr.v_vres_not_contiguous + sr.v_mask_popcount + sr.v_width + sr.v_stream_not_suffix,
                                            sr.done ? "done" : "ABORTED", seconds(t1));
                            }
                            if (rowcomp) {
                                RowCompressedMeta rm; rm.matrix = meta.matrix; rm.ordering = label; rm.width = width; rm.nnz_LU = meta.nnz_LU; rm.max_work = rowcomp_max_work;
                                auto t1 = std::chrono::steady_clock::now();
                                RowCompressedResult rr = hislu_row_compressed_stats(plan, sym, dirbuf, rm);
                                kv(("t_rowcomp_s_W" + std::to_string(width)).c_str(), num(seconds(t1)));
                                kv(("rowcomp_W" + std::to_string(width)).c_str(), rr.segments_done ? "done" : "aborted(max_work)");
                                std::printf("W=%d row-compressed: V=%lld V_row=%lld applies=%llu segments %s %.2fs\n", width, rr.V, rr.V_row, rr.applies,
                                            rr.segments_done ? "done" : "ABORTED", seconds(t1));
                            }
                            kv(("t_plan_s_W" + std::to_string(width)).c_str(), num(t_plan));
                            kv(("t_stats_s_W" + std::to_string(width)).c_str(), num(seconds(t0)));
                        }
                        kv("status", "ok");
                    }
                }
            }
        }
    } catch (const std::exception& e) {
        std::fprintf(stderr, "ERROR: %s\n", e.what());
        // HiSLU throws this when nnz(L+U) does not fit its 32-bit offsets: a size limit, not a failure of the tool.
        if (std::strstr(e.what(), "32-bit")) { kv("status", std::string("skipped: HiSLU limit: ") + e.what()); status = 4; }
        else { kv("status", std::string("error: ") + e.what()); status = 1; }
    }
    FILE* f = std::fopen((outdir + "/run_info.txt").c_str(), "w");
    if (f) { std::fputs(info_txt.str().c_str(), f); std::fclose(f); }
    return status;
}
