// raw_bench host (XRT native API): HBM write-to-read visibility across AXI ports (SPEC_M1 5.1). One CSV row per point.
// Usage: raw_bench_host --xclbin F [--out raw_results.csv] [--quick] [--load-only] [--n N] [--b 1,4,5,6,7] [--attach 12,13,...,19]
//                       [--far PC] [--mhz F] [--device I] [--no-xpc]
//   --attach: pseudo-channel (= HBM SAXI index) each port p0..p7 attaches to, from the link (README.md); default 12..19.
//   Sweep (full): B in --b x gap {0,1,2,4,8,16,64,256} x stride {1, 64, 4097} beats x BO bank {A's PC, B's PC, far PC}, mode 0, n = 100000;
//                 cross-PC: 1 GiB BO in the HBM[0:31] group, stride 4M+1 beats (256 MiB + 64 B: consecutive trials in different PCs), gaps {0,1,16};
//                 negative controls: modes 1 and 2 x B x bank {A, B, far} x stride {1, 64}.
//   --quick: n = 10000, B {1,7}, gaps {0,16}, strides {1,64}, banks {A, far}, negative controls on bank A stride 1, cross-PC gap 0.
// Exit code: 0 only if every mode-0 point has 0 mismatches and the final-memory check passes; 2 positive mismatches / final check failed;
//            3 kernel timeout; 1 usage / setup error. Negative-control mismatches are reported, never fail the run.
#include <xrt/xrt_bo.h>
#include <xrt/xrt_device.h>
#include <xrt/xrt_kernel.h>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

static const int NREC = 16, RES_WORDS = 8 + 4 * NREC;
static void pat(uint32_t seed, uint32_t k, uint32_t* w) {   // must match raw_bench.cpp pat()
    w[0] = k; w[1] = seed;
    for (uint32_t j = 2; j < 16; ++j) w[j] = (k * 0x9E3779B1u) ^ (seed * 0x85EBCA6Bu) ^ (0x27D4EB2Fu * j);
}
static std::vector<int> parse_list(const char* s) { std::vector<int> v; std::string t(s); size_t p = 0;
    while (p <= t.size()) { size_t q = t.find(',', p); if (q == std::string::npos) q = t.size(); if (q > p) v.push_back(atoi(t.substr(p, q - p).c_str())); p = q + 1; } return v; }

int main(int argc, char** argv) {
    std::string xclbin, out = "raw_results.csv"; bool quick = false, load_only = false, xpc = true; int device_index = 0, n_arg = 0, far_pc = -1; double mhz = 250.0;
    std::vector<int> attach = {12, 13, 14, 15, 16, 17, 18, 19}, blist;
    for (int i = 1; i < argc; ++i) { std::string a = argv[i];
        if (a == "--xclbin" && i + 1 < argc) xclbin = argv[++i]; else if (a == "--out" && i + 1 < argc) out = argv[++i];
        else if (a == "--quick") quick = true; else if (a == "--load-only") load_only = true; else if (a == "--no-xpc") xpc = false;
        else if (a == "--n" && i + 1 < argc) n_arg = atoi(argv[++i]); else if (a == "--device" && i + 1 < argc) device_index = atoi(argv[++i]);
        else if (a == "--far" && i + 1 < argc) far_pc = atoi(argv[++i]); else if (a == "--mhz" && i + 1 < argc) mhz = atof(argv[++i]);
        else if (a == "--b" && i + 1 < argc) blist = parse_list(argv[++i]); else if (a == "--attach" && i + 1 < argc) attach = parse_list(argv[++i]);
        else { fprintf(stderr, "bad argument %s\n", argv[i]); return 1; } }
    if (xclbin.empty() || attach.size() != 8) { fprintf(stderr, "usage: raw_bench_host --xclbin F [--out F] [--quick] [--load-only] [--n N] [--b list] [--attach 8 PCs] [--far PC] [--mhz F]\n"); return 1; }
    if (blist.empty()) blist = quick ? std::vector<int>{1, 7} : std::vector<int>{1, 4, 5, 6, 7};
    for (int b : blist) if (b < 1 || b > 7) { fprintf(stderr, "B must be in 1..7\n"); return 1; }
    if (far_pc < 0) far_pc = (attach[0] + 16) % 32;
    const int n = n_arg > 0 ? n_arg : quick ? 10000 : 100000;

    xrt::device dev(device_index); auto uuid = dev.load_xclbin(xclbin);
    if (load_only) { printf("loaded %s\n", xclbin.c_str()); return 0; }
    xrt::kernel k(dev, uuid, "raw_bench");
    FILE* csv = fopen(out.c_str(), "a"); if (!csv) { fprintf(stderr, "cannot open %s\n", out.c_str()); return 1; }
    fprintf(csv, "# xclbin=%s attach(p0..p7)=%d,%d,%d,%d,%d,%d,%d,%d far=%d n=%d mhz=%.1f quick=%d; group = PC/4\n", xclbin.c_str(), attach[0], attach[1], attach[2], attach[3], attach[4], attach[5], attach[6], attach[7], far_pc, n, mhz, (int)quick);
    fprintf(csv, "kind,mode,bsel,a_pc,b_pc,same_group,bo,bo_addr,gap,stride_beats,span_beats,base_beats,n,seed,mismatches,torn,stale_old_pattern,final_bad,time_s,ns_per_trial,cycles_per_trial,records\n");

    xrt::bo res(dev, RES_WORDS * 8, k.group_id(0));
    uint64_t* rp = res.map<uint64_t*>();
    const size_t bank_beats = size_t(1) << 20;   // 64 MiB BO per bank
    std::map<int, xrt::bo> bank_bo;
    auto init_bo = [&](xrt::bo& b, size_t beats) { uint32_t* p = b.map<uint32_t*>(); for (size_t i = 0; i < beats; ++i) pat(0xFFFFFFFFu, uint32_t(i), p + i * 16); b.sync(XCL_BO_SYNC_BO_TO_DEVICE); };
    auto get_bank = [&](int pc) -> xrt::bo& {
        auto it = bank_bo.find(pc); if (it != bank_bo.end()) return it->second;
        xrt::bo b(dev, bank_beats * 64, xrt::bo::flags::normal, (xrt::memory_group)pc); init_bo(b, bank_beats);
        printf("BO bank HBM[%d]: device address 0x%llx\n", pc, (unsigned long long)b.address());
        return bank_bo.emplace(pc, b).first->second; };

    uint32_t seed_ctr = 0; int pos_points = 0, pos_bad = 0, neg_points = 0, neg_stale_points = 0; double t_empty = 0;
    auto launch = [&](xrt::bo& bo, int nn, int base, int stride, int span, int gap, int bsel, int mode, int seed, double& t) -> bool {
        auto t0 = std::chrono::steady_clock::now();
        auto r = k(res, bo, bo, bo, bo, bo, bo, bo, bo, nn, base, stride, span, gap, bsel, mode, seed, 0);
        if (r.wait(std::chrono::milliseconds(20000)) != ERT_CMD_STATE_COMPLETED) return false;
        t = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); return true; };
    {   // empty kernel (n = 0): median of 21 launches, subtracted from the per-trial time
        xrt::bo& b0 = get_bank(attach[0]); std::vector<double> ts;
        for (int i = 0; i < 21; ++i) { double t; if (!launch(b0, 0, 0, 1, 1024, 0, 1, 0, 1, t)) { fprintf(stderr, "empty kernel timeout\n"); fprintf(csv, "error,timeout,empty\n"); fclose(csv); return 3; } ts.push_back(t); }
        std::sort(ts.begin(), ts.end()); t_empty = ts[10];
        fprintf(csv, "empty,,,,,,,,,,,,0,,,,,,%.9f,,,median of 21\n", t_empty); printf("empty kernel: %.1f us\n", t_empty * 1e6);
    }
    // one measurement point
    auto point = [&](const char* kind, xrt::bo& bo, const char* bo_name, int mode, int bsel, int gap, int stride, int span, int base) -> int {
        const uint32_t seed = ++seed_ctr; double t = 0;
        stride %= span;
        if (!launch(bo, n, base, stride, span, gap, bsel, mode, (int)seed, t)) {
            fprintf(stderr, "kernel did not complete within 20 s (%s mode %d B p%d gap %d): stopping\n", kind, mode, bsel, gap);
            fprintf(csv, "error,%d,%d,,,,%s,,%d,%d,,,%d,%u,timeout\n", mode, bsel, bo_name, gap, stride, n, seed); fclose(csv); std::exit(3); }
        res.sync(XCL_BO_SYNC_BO_FROM_DEVICE);
        const uint64_t mism = rp[0], torn = rp[1], done = rp[2];
        bool hdr_ok = rp[3] == 0x5241574245ULL && done == (uint64_t)n && rp[4] == (uint64_t)mode && rp[5] == (uint64_t)bsel;
        // records: decode the observed beat (word0 = trial k', word1 = seed'); "old" = an earlier pattern of this point or of an earlier point / host init
        std::string recs; int stale = 0;
        for (int i = 0; i < NREC && i < (int)mism; ++i) {
            const uint64_t kk = rp[8 + 4 * i], off = rp[9 + 4 * i], w = rp[10 + 4 * i], c = rp[11 + 4 * i];
            const uint32_t ok_ = uint32_t(w), os = uint32_t(w >> 32); const bool cons = c & 1;
            const bool old = cons && ((os == seed && ok_ < kk) || os < seed || os == 0xFFFFFFFFu); stale += old;
            if (i < 4) { char buf[128]; snprintf(buf, sizeof buf, "%sk%llu@%llu=s%u/k%u%s", recs.empty() ? "" : " ", (unsigned long long)kk, (unsigned long long)off, os, ok_, cons ? "" : "(torn)"); recs += buf; }
        }
        // final memory: the last write to each of the last <= 256 distinct addresses must be in place (A's writes really landed)
        int final_bad = 0;
        { std::set<long long> seen; long long offk = base + (long long)((uint64_t(n - 1) * stride) % span);
          for (int kk = n - 1; kk >= 0 && (int)seen.size() < 256; --kk) {
              if (seen.insert(offk).second) {
                  bo.sync(XCL_BO_SYNC_BO_FROM_DEVICE, 64, size_t(offk) * 64);
                  uint32_t want[16]; pat(seed, uint32_t(kk), want); const uint32_t* got = bo.map<uint32_t*>() + offk * 16;
                  if (memcmp(want, got, 64) != 0) ++final_bad; }
              offk -= stride; if (offk < base) offk += span; } }
        if (!hdr_ok) final_bad += 1000000;
        const double ns = (t - t_empty) / n * 1e9;
        const int apc = attach[0], bpc = attach[bsel];
        fprintf(csv, "%s,%d,%d,%d,%d,%d,%s,0x%llx,%d,%d,%d,%d,%d,%u,%llu,%llu,%d,%d,%.9f,%.2f,%.1f,%s\n", kind, mode, bsel, apc, bpc, apc / 4 == bpc / 4, bo_name,
                (unsigned long long)bo.address(), gap, stride, span, base, n, seed, (unsigned long long)mism, (unsigned long long)torn, stale, final_bad, t, ns, ns * mhz / 1000.0, recs.c_str());
        fflush(csv);
        if (mode == 0) { ++pos_points; if (mism || final_bad) { ++pos_bad; printf("POSITIVE MISMATCH: %s B=p%d bo=%s gap=%d stride=%d: %llu mismatches, final_bad %d %s\n", kind, bsel, bo_name, gap, stride, (unsigned long long)mism, final_bad, recs.c_str()); } }
        else { ++neg_points; if (mism) ++neg_stale_points; if (final_bad) printf("negative control %s B=p%d mode %d: final memory check failed (%d)\n", kind, bsel, mode, final_bad); }
        return (int)mism;
    };

    const std::vector<int> gaps = quick ? std::vector<int>{0, 16} : std::vector<int>{0, 1, 2, 4, 8, 16, 64, 256};
    const std::vector<int> strides = quick ? std::vector<int>{1, 64} : std::vector<int>{1, 64, 4097};
    const std::vector<int> neg_strides = quick ? std::vector<int>{1} : std::vector<int>{1, 64};
    for (int b : blist) {
        std::vector<std::pair<std::string, int>> banks = {{"A", attach[0]}, {"B", attach[b]}, {"far", far_pc}};
        if (quick) banks = {{"A", attach[0]}, {"far", far_pc}};
        if (banks.size() == 3 && attach[b] == attach[0]) banks.erase(banks.begin() + 1);
        for (auto& bk : banks) {
            xrt::bo& bo = get_bank(bk.second); char name[32]; snprintf(name, sizeof name, "HBM[%d](%s)", bk.second, bk.first.c_str());
            for (int s : strides) for (int g : gaps) point("pos", bo, name, 0, b, g, s, (int)bank_beats, 0);
            if (!quick || bk.first == "A") for (int mode = 1; mode <= 2; ++mode) for (int s : neg_strides) point("neg", bo, name, mode, b, 0, s, (int)bank_beats, 0);
        }
        printf("B = p%d (PC %d, %s group as A): done, positive points %d, bad %d\n", b, attach[b], attach[b] / 4 == attach[0] / 4 ? "same" : "other", pos_points, pos_bad);
    }
    if (xpc) {   // cross-PC: 1 GiB BO in the HBM[0:31] group, consecutive trials in different pseudo-channels
        const size_t big_beats = size_t(1) << 24; bool ok = true; std::string err;
        try {
            xrt::bo big(dev, big_beats * 64, k.group_id(1)); init_bo(big, big_beats);
            const unsigned long long a = big.address(); printf("cross-PC BO: device address 0x%llx (PC %llu..%llu if HBM starts at 0)\n", a, a >> 28, (a + (big_beats * 64) - 1) >> 28);
            char name[64]; snprintf(name, sizeof name, "1GiB_HBM[0:31]");
            const std::vector<int> xg = quick ? std::vector<int>{0} : std::vector<int>{0, 1, 16};
            for (int b : blist) { for (int g : xg) point("xpc", big, name, 0, b, g, (1 << 22) + 1, (int)big_beats, 0); if (!quick) point("xpc_neg", big, name, 1, b, 0, (1 << 22) + 1, (int)big_beats, 0); }
        } catch (const std::exception& e) { ok = false; err = e.what(); }
        if (!ok) { fprintf(csv, "xpc,skipped,,,,,,,,,,,,,,,,,,,,%s\n", err.c_str()); printf("cross-PC BO failed: %s (skipped)\n", err.c_str()); }
    }
    fprintf(csv, "# summary: positive points %d, with mismatches/final errors %d; negative-control points %d, with stale data seen %d\n", pos_points, pos_bad, neg_points, neg_stale_points);
    fclose(csv);
    printf("SUMMARY: positive points %d, bad %d; negative-control points %d, saw stale data in %d\n", pos_points, pos_bad, neg_points, neg_stale_points);
    if (neg_stale_points == 0) printf("WARNING: no negative-control point saw stale data: the sensitivity of the test is not demonstrated\n");
    printf(pos_bad ? "RAW VISIBILITY FAILED\n" : "RAW VISIBILITY PASSED\n");
    return pos_bad ? 2 : 0;
}
