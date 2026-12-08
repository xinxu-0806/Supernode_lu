// host_m0 — board host of the M0 kernel (XRT native API). FACT is factorized in place: ONE buffer object is passed to both fact_rd and fact_wr
// (docs/TOOLCHAIN_NOTES.md 11; the link must connect both ports to the same HBM group, HBM[0:31]). The golden (tools/golden) runs in this process on the same
// streams and FACT image; the board's FACT image must equal it byte for byte, the zero-pivot records (sorted) and the LOG counters must agree.
// Usage: host_m0 --xclbin F --plan DIR [--device N|BDF] [--out DIR] [--runs K]
//   DIR from snlu_plan (memq.bin compq.bin diagq.bin fact.bin isa_regs.txt). --out: write fact_board.bin and log_board.bin there.
//   --runs K: K invocations in one session, each from the original FACT image (TASK_M0 3: each must complete and match).
// Wall clock per run = start to completion as seen by the host (includes the launch overhead, about 31-38 us on this card).
// No fork / system() in this process (it holds BOs).
#include <xrt/xrt_bo.h>
#include <xrt/xrt_device.h>
#include <xrt/xrt_kernel.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>
#include "golden.h"
#include "isa.h"

static std::vector<uint8_t> rd(const std::string& p) { std::ifstream f(p, std::ios::binary); return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>()); }
static std::vector<uint32_t> to_u32(const std::vector<uint8_t>& b) { std::vector<uint32_t> v(b.size() / 4); std::memcpy(v.data(), b.data(), v.size() * 4); return v; }
static void wr(const std::string& p, const void* d, size_t n) { std::ofstream f(p, std::ios::binary); f.write(static_cast<const char*>(d), n); }

// LOG words (ISA_v0.1 10.2, ISA_v0.2_DELTA 6): header word w; heartbeat / performance slot k (bytes 64 k + 64)
static uint32_t lw(const std::vector<uint8_t>& lg, size_t byte) { uint32_t u; std::memcpy(&u, &lg[byte], 4); return u; }
static void print_heartbeats(const std::vector<uint8_t>& lg, const char* when) {   // the ring: where each queue was, the counters, the cycle count (locating a hang)
  const uint32_t n = lw(lg, 4 * 8); std::printf("heartbeats (%s): %u written%s\n", when, n, n > 64 ? " (ring wrapped)" : "");
  for (uint32_t q = n > 64 ? n - 63 : 1; q <= n; ++q) { const size_t b = 64 * (q & 63) + 64; if (lw(lg, b) != q) continue;
    if (q + 3 > n) std::printf("  hb %u: cycles %llu LD %u ST %u CP %u DG %u SR %u MEMQ pos %u COMPQ pos %u DIAGQ pos %u\n", q, (unsigned long long)lw(lg, b + 4) | ((unsigned long long)lw(lg, b + 8) << 32),
                               lw(lg, b + 12), lw(lg, b + 16), lw(lg, b + 20), lw(lg, b + 32), lw(lg, b + 40), lw(lg, b + 24), lw(lg, b + 28), lw(lg, b + 36)); }
}
static void print_perf(const std::vector<uint8_t>& lg) {   // the same lines as tb_m0 --perf (hw/m0/calib_compare.py reads them)
  auto pw = [&](int slot, int k) { return lw(lg, 64 * slot + 64 + 4 * k); };
  std::printf("PERF magic=%08x total_cycles=%u ld=%u st=%u cp=%u dg=%u sr=%u\n", pw(0, 15), pw(0, 1), pw(0, 3), pw(0, 4), pw(0, 5), pw(0, 8), pw(0, 10));
  std::printf("PERF memdecode wait_ld=%u wait_st=%u wait_cp=%u wait_dg=%u wait_sr=%u blocked_waits=%u t_end=%u instrs=%u\n", pw(1, 0), pw(1, 1), pw(1, 2), pw(1, 3), pw(1, 4), pw(1, 5), pw(1, 6), pw(1, 7));
  std::printf("PERF compengine wait_ld=%u wait_st=%u wait_cp=%u wait_dg=%u wait_sr=%u blocked_waits=%u t_end=%u trsms=%u groups=%u targets=%u\n", pw(2, 0), pw(2, 1), pw(2, 2), pw(2, 3), pw(2, 4), pw(2, 5), pw(2, 6), pw(2, 7), pw(2, 8), pw(2, 9));
  std::printf("PERF diag wait_ld=%u wait_st=%u wait_cp=%u wait_dg=%u wait_sr=%u blocked_waits=%u t_end=%u diags=%u compute_cycles=%u read_cycles=%u lu_cycles=%u inv_cycles=%u\n", pw(3, 0), pw(3, 1), pw(3, 2), pw(3, 3), pw(3, 4), pw(3, 5), pw(3, 6), pw(3, 7), pw(3, 8), pw(3, 9), pw(3, 10), pw(3, 11));
  std::printf("PERF memload loads=%u vectors=%u load_iterations=%u data_stall=%u pool_stall=%u pivchk_beats=%u pivchk_iterations=%u t_end=%u\n", pw(4, 0), pw(4, 1), pw(4, 2), pw(4, 3), pw(4, 4), pw(4, 5), pw(4, 6), pw(4, 7));
  std::printf("PERF memstore stores=%u vectors=%u store_iterations=%u pivchk_beats=%u pivchk_iterations=%u t_end=%u\n", pw(5, 0), pw(5, 1), pw(5, 2), pw(5, 3), pw(5, 4), pw(5, 5));
  std::printf("PERF cp instructions=%u sum_latency=%u max_latency=%u min_latency=%u\n", pw(7, 0), pw(7, 1), pw(7, 2), pw(7, 3));
  std::printf("PERF arrayexec apply_beats=%u trsm_beats=%u resident_rows=%u instr_ends=%u idle_iterations=%u t_end=%u\n", pw(6, 0), pw(6, 1), pw(6, 2), pw(6, 3), pw(6, 4), pw(6, 5));
  for (int g = 0; g < 2; ++g) std::printf("PERF pool%d cycles=%u busy=%u two_grants=%u waiting_cycles=%u waiting_sum=%u tgt_wr=%u tgt_rd=%u src_rd=%u res_rd=%u diag_wr=%u diag_rd=%u mem_wr=%u mem_rd=%u\n", g, pw(8 + g, 0), pw(8 + g, 1), pw(8 + g, 2), pw(8 + g, 3), pw(8 + g, 4), pw(8 + g, 5), pw(8 + g, 6), pw(8 + g, 7), pw(8 + g, 8), pw(8 + g, 9), pw(8 + g, 10), pw(8 + g, 11), pw(8 + g, 12));
}
int main(int argc, char** argv) {
  std::string xclbin, dir, out, device = "0"; int runs = 1;
  for (int i = 1; i < argc; ++i) { std::string a = argv[i];
    if (a == "--xclbin" && i + 1 < argc) xclbin = argv[++i]; else if (a == "--plan" && i + 1 < argc) dir = argv[++i]; else if (a == "--out" && i + 1 < argc) out = argv[++i];
    else if (a == "--device" && i + 1 < argc) device = argv[++i];   // index or BDF (0000:17:00.1)
    else if (a == "--runs" && i + 1 < argc) runs = std::atoi(argv[++i]);
    else { std::fprintf(stderr, "bad argument %s\n", argv[i]); return 2; } }
  if (xclbin.empty() || dir.empty()) { std::fprintf(stderr, "usage: host_m0 --xclbin F --plan DIR [--device N] [--out DIR] [--runs K]\n"); return 2; }
  std::vector<uint8_t> memq = rd(dir + "/memq.bin"), compq = rd(dir + "/compq.bin"), diagq = rd(dir + "/diagq.bin"), fact = rd(dir + "/fact.bin");
  isa::Regs regs; if (memq.empty() || fact.empty() || !regs.load(dir + "/isa_regs.txt")) { std::fprintf(stderr, "cannot read the plan in %s\n", dir.c_str()); return 2; }
  if (regs.pool_group_addrs > 147456u) { std::fprintf(stderr, "plan for a pool of %u addresses per group; the kernel has 147456 (POOL_ADDR 294,912): re-plan with --pool 294912\n", regs.pool_group_addrs); return 2; }
  for (auto* q : {&memq, &compq, &diagq, &fact}) q->resize((q->size() + 63) / 64 * 64, 0);

  // golden first (pivot floor rule b: sqrt(eps_fp32) * max|FACT|, as tb_m0 and snlu_golden)
  double maxM = 0; { const float* fv = reinterpret_cast<const float*>(fact.data()); for (size_t q = 0; q < fact.size() / 4; ++q) maxM = std::max(maxM, (double)std::fabs(fv[q])); }
  const float floor_f = float(std::sqrt(std::ldexp(1.0, -23)) * maxM); uint32_t floor_bits; std::memcpy(&floor_bits, &floor_f, 4);
  golden::Options go; go.pivot_floor = floor_f; go.ring_depth = regs.inv_ring_depth; go.pool_group_addrs = regs.pool_group_addrs;
  const std::vector<uint32_t> m32 = to_u32(memq), c32 = to_u32(compq), d32 = to_u32(diagq);
  golden::Result g = golden::run(m32.data(), m32.size(), c32.data(), c32.size(), d32.data(), d32.size(), fact.data(), fact.size(), go);
  if (!g.ok) { std::printf("golden failed: %s\n", g.error.c_str()); return 1; }
  const size_t log_bytes = 64 * (65 + 1 + (g.pivots.size() + 7) / 8 + 8);

  xrt::device dev = device.find(':') != std::string::npos ? xrt::device(device) : xrt::device(std::atoi(device.c_str())); auto uuid = dev.load_xclbin(xclbin);
  std::printf("device %s, xclbin %s loaded\n", device.c_str(), xclbin.c_str());
  xrt::kernel k(dev, uuid, "M0");
  if (k.group_id(0) != k.group_id(1)) { std::printf("fact_rd and fact_wr are in different memory groups (%d, %d): link both to HBM[0:31]\n", k.group_id(0), k.group_id(1)); return 3; }
  xrt::bo bf(dev, fact.size(), k.group_id(0));   // one BO on both FACT ports: in place
  xrt::bo bm(dev, memq.size(), k.group_id(2)), bc(dev, compq.size(), k.group_id(3)), bd(dev, diagq.size(), k.group_id(4)), bl(dev, log_bytes, k.group_id(5));
  bm.write(memq.data()); bm.sync(XCL_BO_SYNC_BO_TO_DEVICE); bc.write(compq.data()); bc.sync(XCL_BO_SYNC_BO_TO_DEVICE); bd.write(diagq.data()); bd.sync(XCL_BO_SYNC_BO_TO_DEVICE);
  bool all_ok = true;
  for (int r = 0; r < runs; ++r) {
    bf.write(fact.data()); bf.sync(XCL_BO_SYNC_BO_TO_DEVICE);
    std::vector<uint8_t> zero(log_bytes, 0); bl.write(zero.data()); bl.sync(XCL_BO_SYNC_BO_TO_DEVICE);
    const auto t0 = std::chrono::steady_clock::now();
    auto run = k(bf, bf, bm, bc, bd, bl, uint32_t(memq.size() / 64), uint32_t(compq.size() / 64), uint32_t(diagq.size() / 64), uint32_t(fact.size() / 64), regs.pool_group_addrs, floor_bits, 0u);
    const auto st = run.wait(std::chrono::milliseconds(60000));
    const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
    if (st != ERT_CMD_STATE_COMPLETED) {   // read the LOG while the kernel hangs: the heartbeat ring says where each queue stopped; no reset (DECISIONS: stop on error)
      std::printf("run %d: kernel did not complete within 60 s (state %d); stop, do not reset without approval\n", r, int(st));
      std::vector<uint8_t> log(log_bytes); bl.sync(XCL_BO_SYNC_BO_FROM_DEVICE); bl.read(log.data()); print_heartbeats(log, "hang");
      if (!out.empty()) wr(out + "/log_hang.bin", log.data(), log.size());
      return 4; }
    bf.sync(XCL_BO_SYNC_BO_FROM_DEVICE); bl.sync(XCL_BO_SYNC_BO_FROM_DEVICE);
    std::vector<uint8_t> got(fact.size()), log(log_bytes); bf.read(got.data()); bl.read(log.data());
    size_t bad = 0, first = ~size_t(0); for (size_t i = 0; i < got.size(); i += 64) if (std::memcmp(&got[i], &g.image[i], 64)) { ++bad; if (first == ~size_t(0)) first = i / 64; }
    auto hw = [&](int w) { uint32_t u; std::memcpy(&u, &log[4 * w], 4); return u; };
    std::vector<std::pair<uint32_t, uint32_t>> kr, gr;
    for (uint32_t q = 0; q < hw(1); ++q) { uint32_t c, kd; std::memcpy(&c, &log[4160 + 8 * q], 4); std::memcpy(&kd, &log[4160 + 8 * q + 4], 4); kr.push_back({c, kd}); }
    for (auto& p : g.pivots) gr.push_back({p.column, p.kind});
    std::sort(kr.begin(), kr.end()); std::sort(gr.begin(), gr.end());
    const bool cnt_ok = (hw(0) & ~16u) == (g.nonfinite ? 3u : 1u) && hw(2) == uint32_t(g.nonfinite) && hw(3) == g.ld && hw(4) == g.st && hw(5) == g.cp && hw(9) == g.dg && hw(11) == g.sr && hw(12) == g.pivchks;
    const bool ok = !bad && kr == gr && cnt_ok; all_ok &= ok;
    std::printf("run %d: %.1f us wall; %zu beats, %zu differ%s; zero-pivot records %u (golden %zu) %s; LOG status %u LD %u ST %u CP %u DG %u SR %u PIVCHK %u %s -> %s\n", r, us, got.size() / 64, bad,
                bad ? (" (first at beat " + std::to_string(first) + ")").c_str() : "", hw(1), gr.size(), kr == gr ? "equal" : "DIFFER", hw(0), hw(3), hw(4), hw(5), hw(9), hw(11), hw(12), cnt_ok ? "ok" : "MISMATCH", ok ? "PASS" : "FAIL");
    print_perf(log); print_heartbeats(log, "end");
    if (!out.empty() && r == 0) { wr(out + "/fact_board.bin", got.data(), got.size()); wr(out + "/log_board.bin", log.data(), log.size()); }
  }
  std::printf(all_ok ? "M0 BOARD PASSED\n" : "M0 BOARD FAILED\n");
  return all_ok ? 0 : 1;
}
