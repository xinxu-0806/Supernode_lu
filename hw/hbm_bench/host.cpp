// hbm_bench host (XRT native API). Runs the measurement matrix of TASK_M-1 step 6 and writes one CSV row per measurement.
// Usage: hbm_bench_host --xclbin F --placement local|near|far [--attach 1,2,...,8] [--quick] [--out results.csv] [--bo-test]
//                       [--check] [--writes-only] [--min-burst-bytes N] [--no-extra]
//   --check: only the check point (read and write, 4 KB bursts, 4 outstanding, port 0) with data verification; exit 0 if correct
//   Write points with burst beats x outstanding >= 1024 are always skipped (the burst_maxi write buffer deadlocks there, 2026-11-30).
//   local: local.xclbin (p_i connected to HBM[4i] only), buffer in that pseudo-channel;
//   near : global.xclbin (every port on HBM[0:31]); port i attaches to the HBM subsystem at AXI port attach[i] (from the link's automation_summary.txt:
//          hmss_0/S01..S08 for p0..p7) and its buffer is in pseudo-channel attach[i];
//   far  : global.xclbin, buffer in pseudo-channel (attach[i] + 16) mod 32 (through the switch network).
// Each measurement: the kernel is run 3 times; the median time is used. Bandwidth = bytes / time; latency (burst 1, 1 outstanding) = (time - t_empty) / nreq.
#include <xrt/xrt_bo.h>
#include <xrt/xrt_device.h>
#include <xrt/xrt_kernel.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

int main(int argc, char** argv) {
    std::string xclbin, placement = "local", out = "hbm_bench_results.csv"; int attach[8] = {1, 2, 3, 4, 5, 6, 7, 8}; bool quick = false, bo_test = false, check = false, load_only = false, writes_only = false, no_extra = false; int device_index = 0, min_burst_bytes = 0;
    for (int i = 1; i < argc; ++i) { std::string a = argv[i];
        if (a == "--xclbin" && i + 1 < argc) xclbin = argv[++i]; else if (a == "--placement" && i + 1 < argc) placement = argv[++i]; else if (a == "--out" && i + 1 < argc) out = argv[++i];
        else if (a == "--quick") quick = true; else if (a == "--check") check = true; else if (a == "--load-only") load_only = true; else if (a == "--writes-only") writes_only = true; else if (a == "--no-extra") no_extra = true;
        else if (a == "--min-burst-bytes" && i + 1 < argc) min_burst_bytes = atoi(argv[++i]); else if (a == "--bo-test") bo_test = true; else if (a == "--device" && i + 1 < argc) device_index = atoi(argv[++i]);
        else if (a == "--attach" && i + 1 < argc) { int q = 0; for (char* t = strtok(argv[++i], ","); t && q < 8; t = strtok(nullptr, ",")) attach[q++] = atoi(t); }
        else { fprintf(stderr, "bad argument %s\n", argv[i]); return 1; } }
    if (xclbin.empty()) { fprintf(stderr, "usage: hbm_bench_host --xclbin F --placement local|remote [--quick] [--out F] [--bo-test]\n"); return 1; }
    xrt::device dev(device_index); auto uuid = dev.load_xclbin(xclbin);
    if (load_only) { printf("loaded %s\n", xclbin.c_str()); return 0; }
    xrt::kernel k(dev, uuid, "hbm_bench");
    FILE* csv = fopen(out.c_str(), "a"); if (!csv) return 1;
    fprintf(csv, "# xclbin=%s placement=%s attach=%d,%d,%d,%d,%d,%d,%d,%d; time = median of 3 runs\nkind,mode,burst_beats,burst_bytes,outstanding,ports,nreq,bytes_per_port,time_s,GBps_total,GBps_per_port,latency_ns,note\n", xclbin.c_str(), placement.c_str(), attach[0], attach[1], attach[2], attach[3], attach[4], attach[5], attach[6], attach[7]);
    if (bo_test) {   // 7.5 GiB in one buffer on the HBM[0:31] group of port 0 (global xclbin only)
        const size_t sz = size_t(15) << 29; bool ok = true; std::string err;
        try { xrt::bo big(dev, sz, k.group_id(0)); char* p = big.map<char*>(); for (size_t off = 0; off < sz; off += size_t(1) << 28) p[off] = 1; big.sync(XCL_BO_SYNC_BO_TO_DEVICE, 4096, 0); }
        catch (const std::exception& e) { ok = false; err = e.what(); }
        fprintf(csv, "bo_7_5GiB,%s,,,,,,,,,,,\n", ok ? "allocated" : ("failed: " + err).c_str()); printf("7.5 GiB BO on HBM[0:31]: %s %s\n", ok ? "allocated" : "FAILED", err.c_str());
    }
    const size_t span_beats = size_t(1) << 20;                 // 64 MiB per port (inside one 256 MiB pseudo-channel)
    std::vector<xrt::bo> bufs;
    for (int i = 0; i < 8; ++i) {
        const int bank = placement == "local" ? 4 * i : placement == "near" ? attach[i] : (attach[i] + 16) % 32;
        // memory group: in local.xclbin the argument's own group; in the global xclbin HBM[bank] is mem_topology index `bank`
        xrt::bo b = placement == "local" ? xrt::bo(dev, span_beats * 64, k.group_id(i)) : xrt::bo(dev, span_beats * 64, xrt::bo::flags::normal, (xrt::memory_group)bank);
        uint64_t* p = b.map<uint64_t*>(); for (size_t q = 0; q < span_beats * 8; ++q) p[q] = (uint64_t(i) << 56) ^ (q * 0x9E3779B97F4A7C15ull); b.sync(XCL_BO_SYNC_BO_TO_DEVICE); bufs.push_back(b);
    }
    xrt::bo res(dev, 64, k.group_id(8));
    if (check) {   // read 1024 x 4 KB with 4 outstanding on port 0, compare the XOR (lanes 0 and 7 of every beat); then write and read back
        const int burst = 64, o = 4, nreq = 1024; bool ok = true;
        { auto r = k(bufs[0], bufs[1], bufs[2], bufs[3], bufs[4], bufs[5], bufs[6], bufs[7], res, 0, burst, o, nreq, (int)span_beats, 1);
          if (r.wait(std::chrono::milliseconds(60000)) != ERT_CMD_STATE_COMPLETED) { printf("CHECK read: kernel did not complete within 60 s\n"); return 3; }
          res.sync(XCL_BO_SYNC_BO_FROM_DEVICE); const uint64_t got = res.map<uint64_t*>()[0]; const uint64_t* p = bufs[0].map<uint64_t*>(); uint64_t want = 0;
          for (size_t beat = 0; beat < size_t(nreq) * burst; ++beat) want ^= p[beat * 8] ^ p[beat * 8 + 7];
          printf("CHECK read: XOR got %016llx want %016llx %s\n", (unsigned long long)got, (unsigned long long)want, got == want ? "ok" : "MISMATCH"); ok &= got == want; }
        { auto r = k(bufs[0], bufs[1], bufs[2], bufs[3], bufs[4], bufs[5], bufs[6], bufs[7], res, 0x01, burst, o, nreq, (int)span_beats, 1);
          if (r.wait(std::chrono::milliseconds(60000)) != ERT_CMD_STATE_COMPLETED) { printf("CHECK write: kernel did not complete within 60 s\n"); return 3; }
          res.sync(XCL_BO_SYNC_BO_FROM_DEVICE); const uint64_t resp = res.map<uint64_t*>()[0];
          bufs[0].sync(XCL_BO_SYNC_BO_FROM_DEVICE); const uint32_t* p = bufs[0].map<uint32_t*>(); size_t bad = 0;
          for (size_t q = 0; q < size_t(nreq); ++q) for (int b2 = 0; b2 < burst; ++b2) { const uint32_t* w = p + (q * burst + b2) * 16; if (w[0] != q || w[1] != (uint32_t)b2) ++bad; }
          printf("CHECK write: %llu responses, %zu wrong beats of %d %s\n", (unsigned long long)resp, bad, nreq * burst, (bad == 0 && resp == (uint64_t)nreq) ? "ok" : "MISMATCH"); ok &= bad == 0 && resp == (uint64_t)nreq; }
        fprintf(csv, "check,read+write,64,4096,4,1,1024,,,,,,%s\n", ok ? "data verified" : "MISMATCH"); fclose(csv); printf(ok ? "CHECK PASSED\n" : "CHECK FAILED\n"); return ok ? 0 : 4;
    }
    // write_mask: bit i = 1 -> port i writes. Returns the median of 3 runs.
    auto run_mask = [&](int write_mask, int burst, int outst, int nreq, int ports) {
        double t[3];
        for (int rep = 0; rep < 3; ++rep) {
            auto t0 = std::chrono::steady_clock::now();
            auto r = k(bufs[0], bufs[1], bufs[2], bufs[3], bufs[4], bufs[5], bufs[6], bufs[7], res, write_mask, burst, outst, nreq, (int)span_beats, ports);
            if (r.wait(std::chrono::milliseconds(60000)) != ERT_CMD_STATE_COMPLETED) { fprintf(stderr, "kernel did not complete within 60 s: stopping\n"); fprintf(csv, "error,timeout,,,,,,,,,,,\n"); fclose(csv); std::exit(3); }
            t[rep] = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        }
        std::sort(t, t + 3); return t[1];
    };
    auto run = [&](int mode, int burst, int outst, int nreq, int ports) { return run_mask(mode ? 0xFF : 0, burst, outst, nreq, ports); };
    const double t_empty = run(0, 1, 1, 0, 1);
    fprintf(csv, "empty,0,0,0,0,1,0,0,%.9f,,,,\n", t_empty);
    {   // launch round trip of an empty kernel (nreq = 0, returns at once): 100 runs, median and P99
        std::vector<double> t(100);
        for (auto& x : t) { auto t0 = std::chrono::steady_clock::now(); auto r = k(bufs[0], bufs[1], bufs[2], bufs[3], bufs[4], bufs[5], bufs[6], bufs[7], res, 0, 1, 1, 0, (int)span_beats, 0);
            if (r.wait(std::chrono::milliseconds(60000)) != ERT_CMD_STATE_COMPLETED) { fprintf(stderr, "empty kernel did not complete within 60 s: stopping\n"); fprintf(csv, "error,timeout,,,,,,,,,,,\n"); fclose(csv); std::exit(3); }
            x = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); }
        std::sort(t.begin(), t.end());
        fprintf(csv, "launch,empty,0,0,0,0,0,0,%.9f,,,,median of 100; p99 %.9f s\n", t[50], t[98]);
        printf("empty-kernel launch round trip: median %.1f us, P99 %.1f us\n", t[50] * 1e6, t[98] * 1e6);
    }
    const int bursts[] = {1, 4, 16, 64, 1024}, outs[] = {1, 4, 16, 64}, ports_list[] = {1, 2, 4, 8};
    for (int mode = 0; mode < 2; ++mode) for (int burst : bursts) for (int o : outs) for (int np : ports_list) {
        if (quick && (np != 1 && np != 8)) continue;
        if (writes_only && mode == 0) continue;
        if (burst * 64 < min_burst_bytes) continue;
        if (mode == 1 && std::min(burst, 64) * o >= 1024) { fprintf(csv, "skip,write,%d,%d,%d,%d,,,,,,,burst beats x outstanding >= 1024 (burst_maxi write deadlock)\n", burst, burst * 64, o, np); continue; }
        const int req_beats = burst > 64 ? 64 : burst, reqs_per_xfer = burst > 64 ? burst / 64 : 1;   // a 64 KB transfer = 16 requests of 4 KB
        const size_t bytes_target = size_t(quick ? 64 : 256) << 20;
        int nreq = int(bytes_target / (size_t(req_beats) * 64)); nreq = std::max(nreq, 1024) / reqs_per_xfer * reqs_per_xfer;
        const double t = run(mode, req_beats, o, nreq, (1 << np) - 1);
        const double bytes = double(nreq) * req_beats * 64;
        fprintf(csv, "bw,%s,%d,%d,%d,%d,%d,%.0f,%.9f,%.3f,%.3f,,%s\n", mode ? "write" : "read", burst, burst * 64, o, np, nreq, bytes, t, bytes * np / (t - t_empty) / 1e9, bytes / (t - t_empty) / 1e9, burst <= 4 ? "sync-loop lower bound" : "");
        fflush(csv);
    }
    if (!no_extra) {   // reading and writing at the same time: port 0 reads, port 1 writes, 4 KB bursts, 4 outstanding (16 would hit the write deadlock)
        const int nreq = int((size_t(quick ? 64 : 256) << 20) / 4096); const double t = run_mask(0x02, 64, 4, nreq, 0x03); const double bytes = double(nreq) * 4096;
        fprintf(csv, "mixed,read+write,64,4096,4,2,%d,%.0f,%.9f,%.3f,%.3f,,port 0 reads and port 1 writes in the same run\n", nreq, bytes, t, 2 * bytes / (t - t_empty) / 1e9, bytes / (t - t_empty) / 1e9);
        printf("mixed read+write: %.3f GB/s per port\n", bytes / (t - t_empty) / 1e9);
    }
    if (!no_extra) for (int mode = 0; mode < 2; ++mode) {   // first-beat latency: single-beat requests, one in flight
        const int nreq = quick ? 20000 : 200000; const double t = run(mode, 1, 1, nreq, 1);
        fprintf(csv, "latency,%s,1,64,1,1,%d,%d,%.9f,,,%.1f,sync-loop lower bound\n", mode ? "write" : "read", nreq, nreq * 64, t, (t - t_empty) / nreq * 1e9);
        printf("latency %s: %.1f ns per request (%.1f cycles at 250 MHz)\n", mode ? "write" : "read", (t - t_empty) / nreq * 1e9, (t - t_empty) / nreq * 250e6);
    }
    fclose(csv); return 0;
}
