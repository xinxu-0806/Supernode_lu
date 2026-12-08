// tb_m0 — software simulation of the M0 kernel (TAPA threads) against the golden, in one process.
// Usage: tb_m0 DIR [--level 1] [--twice] [--fact-poke BYTE:HEX] [--corrupt Q:WORD:HEXVALUE] [--bitstream m0.xo] [--fact-shared]   (Q = m, c or d: overwrite one word of MEMQ / COMPQ / DIAGQ;
//   the kernel must end every queue and return; LOG status and error position must equal the golden's)
//   --stall SEED[:DEN]: software simulation with random stalls in every loop of every task (about 1 call in DEN, default 2048; SEED > 0)
//   --floor-bits HEX [--threshold]: explicit pivot floor (default sqrt(eps) * max|FACT|) and the threshold mode (|p| < floor replaced, default: only +-0)
//   --perf: print the performance block of the LOG (docs/ISA_v0.2_DELTA.md section 6) as "PERF unit key=value ..." lines (cycle counts mean something in RTL cosim only)
//   --no-static: skip the static check of the streams (default: every run, except --corrupt, starts with the planner's static check; --level 1 uses its MEMQ-only mode)
//   --fact-shared: fact_rd and fact_wr on one buffer (board host); default: two copies of the image, result from fact_wr
//   --bitstream: RTL cosim of the .xo (TAPA fast cosim, Vivado xsim) instead of software simulation
//   DIR from snlu_plan (memq.bin compq.bin diagq.bin fact.bin isa_regs.txt). The golden (tools/golden) runs on the same streams and FACT image; the
//   kernel's FACT image after the run must equal the golden's byte for byte, the zero-pivot records (sorted) and the final counters must agree.
//   --level 1 (TASK_M0 L1): only the MEMQ (LOAD, STORE with its CP wait replaced by LD >= the LOADs ahead of it, PIVCHK); COMPQ and DIAGQ are END only; the golden runs the same streams
//   without its hazard checks (LOAD then STORE gives the input back, except the unit segments that PIVCHK changed).
#define AP_INT_MAX_W 2048   // as m0.cpp (one definition of the ap_int templates)
#include <ap_int.h>
#include <tapa.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>
#include "golden.h"
#include "isa.h"
#include "static_check.h"
using Word = ap_uint<512>;
extern int g_m0_stall_seed, g_m0_stall_den;
struct M0Audit { std::atomic<uint64_t> iss[4][8], done[4][8]; std::atomic<int> fails; char first[256]; };
extern M0Audit g_m0_audit; extern const unsigned g_m0_audit_size; void m0_audit_reset();   // m0.cpp: counter audit (software simulation)   // m0.cpp: random stalls of the software simulation
void M0(tapa::mmap<Word> fact_rd, tapa::mmap<Word> fact_wr, tapa::mmap<Word> memq, tapa::mmap<Word> compq, tapa::mmap<Word> diagq, tapa::mmap<Word> log,
        uint32_t memq_beats, uint32_t compq_beats, uint32_t diagq_beats, uint32_t fact_beats, uint32_t pool_group_addrs, uint32_t pivot_floor, uint32_t pivot_mode);
static std::vector<uint8_t> rd(const std::string& p) { std::ifstream f(p, std::ios::binary); return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>()); }
static std::vector<Word> to_words(const std::vector<uint8_t>& b) {
  std::vector<Word> w(b.size() / 64);
  for (size_t i = 0; i < w.size(); ++i) for (int k = 0; k < 16; ++k) { uint32_t u; std::memcpy(&u, &b[i * 64 + 4 * k], 4); w[i].range(32 * k + 31, 32 * k) = u; }
  return w;
}
static std::vector<uint32_t> to_u32(const std::vector<uint8_t>& b) { std::vector<uint32_t> v(b.size() / 4); std::memcpy(v.data(), b.data(), v.size() * 4); return v; }
static std::vector<uint8_t> from_u32(const std::vector<uint32_t>& v) { std::vector<uint32_t> p = v; while (p.size() % 16) p.push_back(0); std::vector<uint8_t> b(p.size() * 4); std::memcpy(b.data(), p.data(), b.size()); return b; }
int main(int argc, char** argv) {
  if (argc < 2) { std::fprintf(stderr, "usage: tb_m0 DIR [--level 1]\n"); return 2; }
  const std::string d = argv[1]; int level = 0; bool twice = false; char cq = 0; long cw_pos = -1; uint32_t cw_val = 0; std::vector<std::pair<long, uint32_t>> pokes; std::string bitstream; bool shared = false, no_static = false, threshold = false, perf = false; long floor_override = -1;
  for (int i = 2; i < argc; ++i) { std::string a = argv[i]; if (a == "--level" && i + 1 < argc) level = std::atoi(argv[++i]); else if (a == "--twice") twice = true; else if (a == "--fact-shared") shared = true; else if (a == "--no-static") no_static = true; else if (a == "--perf") perf = true; else if (a == "--threshold") threshold = true;
    else if (a == "--floor-bits" && i + 1 < argc) floor_override = std::strtol(argv[++i], nullptr, 16);
    else if (a == "--stall" && i + 1 < argc) { int sd = 0, dn = 0; if (std::sscanf(argv[++i], "%d:%d", &sd, &dn) >= 1) { g_m0_stall_seed = sd; if (dn > 15) g_m0_stall_den = dn; } }
    else if (a == "--bitstream" && i + 1 < argc) bitstream = argv[++i];
    else if (a == "--fact-poke" && i + 1 < argc) { long p; unsigned v; if (std::sscanf(argv[++i], "%ld:%x", &p, &v) == 2) pokes.push_back({p, v}); }
    else if (a == "--corrupt" && i + 1 < argc) { char q; long p; unsigned v; if (std::sscanf(argv[++i], "%c:%ld:%x", &q, &p, &v) == 3) { cq = q; cw_pos = p; cw_val = v; } } }
  std::vector<uint8_t> memq = rd(d + "/memq.bin"), compq = rd(d + "/compq.bin"), diagq = rd(d + "/diagq.bin"), fact = rd(d + "/fact.bin");
  isa::Regs regs; if (memq.empty() || fact.empty() || !regs.load(d + "/isa_regs.txt")) { std::fprintf(stderr, "cannot read the plan in %s\n", d.c_str()); return 2; }
  if (regs.pool_group_addrs > 147456u) { std::fprintf(stderr, "plan for a pool of %u addresses per group; the kernel has 147456 (POOL_ADDR 294,912): re-plan with --pool 294912\n", regs.pool_group_addrs); return 2; }
  if (level == 1) {   // MEMQ only: LOAD and PIVCHK as they are, STORE with LD >= the LOADs ahead of it instead of its CP wait; COMPQ = DIAGQ = END
    const std::vector<uint32_t> m = to_u32(memq); std::vector<uint32_t> out; size_t i = 0; uint32_t loads = 0, ld_cov = 0;
    for (;;) {
      isa::MemInstr x; if (isa::dec_mem(m.data() + i, m.data() + m.size(), x)) { std::fprintf(stderr, "bad MEMQ\n"); return 2; }
      if (x.op == isa::OP_END) { out.push_back(0); break; }
      isa::Wait w[2]; uint32_t nw = 0; for (uint32_t k = 0; k < x.nwait; ++k) if (x.waits[k].counter != isa::CP) w[nw++] = x.waits[k];
      // a STORE must not read the pool before the LOADs ahead of it have written it (MemLoad and MemStore run concurrently): LD >= LOADs so far
      // (canonical: the wait is written only when the queue order does not cover it yet, as the planner does)
      if (x.op == isa::MEM_STORE) { bool has = false; for (uint32_t k = 0; k < nw; ++k) if (w[k].counter == isa::LD) { w[k].value = std::max(w[k].value, loads); has = true; }
        if (!has && nw < 2 && loads > ld_cov) { w[1] = w[0]; w[0] = isa::Wait{isa::LD, loads}; ++nw; has = true; }   // LD (id 0) first
        for (uint32_t k = 0; k < nw; ++k) if (w[k].counter == isa::LD) ld_cov = std::max(ld_cov, w[k].value); }
      if (x.op == isa::MEM_LOAD) ++loads;
      if (x.op == isa::MEM_PIVCHK) isa::enc_pivchk(out, x.n_vec, x.hbm_addr, x.col0, w, nw); else isa::enc_mem(out, x.op, x.w, x.n_vec, x.hbm_addr, x.pool_addr, w, nw);
      i += x.words();
    }
    memq = from_u32(out); compq = from_u32({0}); diagq = from_u32({0});
  }
  if (!no_static && !cq) {   // every stream goes through the planner's static check first (also the hand-built and the level-1 ones): field checks, waits, abstract execution, read coverage, FACT write-then-read
    StaticCheckOptions so; so.group_addrs = regs.pool_group_addrs; so.ring_depth = regs.inv_ring_depth; so.fact_units = fact.size() / 64; so.mem_only = level == 1;
    const std::vector<uint32_t> sm = to_u32(memq), sc = to_u32(compq), sd = to_u32(diagq);
    const StaticCheckResult sr = static_check(sm.data(), sm.size(), sc.data(), sc.size(), sd.data(), sd.size(), so);
    if (!sr.ok) { std::printf("static check FAILED on the streams of %s (%llu violations)\n", d.c_str(), (unsigned long long)sr.violations); for (auto& m : sr.messages) std::printf("  %s\n", m.c_str()); std::printf("M0 CSIM FAILED\n"); return 1; }
  }
  for (auto& pk : pokes) std::memcpy(&fact[pk.first], &pk.second, 4);   // --fact-poke BYTE:HEX: overwrite one FP32 of the FACT image (e.g. a zero pivot)
  if (cq) { std::vector<uint8_t>& q = cq == 'm' ? memq : cq == 'c' ? compq : diagq; uint32_t v = cw_val; std::memcpy(&q[4 * cw_pos], &v, 4); }
  // the golden's pivot floor rule (snlu_golden, mode b): sqrt(eps_fp32) * max|FACT|
  double maxM = 0; { const float* fv = reinterpret_cast<const float*>(fact.data()); for (size_t q = 0; q < fact.size() / 4; ++q) maxM = std::max(maxM, (double)std::fabs(fv[q])); }
  float floor_f = float(std::sqrt(std::ldexp(1.0, -23)) * maxM); uint32_t floor_bits; if (floor_override >= 0) { floor_bits = uint32_t(floor_override); std::memcpy(&floor_f, &floor_bits, 4); } else std::memcpy(&floor_bits, &floor_f, 4);
  golden::Options go; go.pivot_floor = floor_f; go.pivot_threshold = threshold; go.ring_depth = regs.inv_ring_depth; go.pool_group_addrs = regs.pool_group_addrs; go.check_hazards = level != 1;
  const std::vector<uint32_t> m32 = to_u32(memq), c32 = to_u32(compq), d32 = to_u32(diagq);
  golden::Result g = golden::run(m32.data(), m32.size(), c32.data(), c32.size(), d32.data(), d32.size(), fact.data(), fact.size(), go);
  if (!g.ok && !cq) { std::printf("golden failed: %s\n", g.error.c_str()); return 1; }
  std::vector<Word> fr, fw, mw = to_words(memq), cw = to_words(compq), dw = to_words(diagq), log;
  if (g_m0_audit_size != sizeof(M0Audit)) { std::fprintf(stderr, "M0Audit differs between m0.cpp and tb_m0.cpp\n"); return 2; }
  bool audit_fail = false;
  for (int run = 0; run < (twice ? 2 : 1); ++run) {   // --twice: two invocations in one session, each from the original FACT image (TASK_M0 3)
    // fact_rd and fact_wr get separate copies of the image (in cosim and on the board they are separate buffers anyway): no read in a run may
    // depend on a write of the same run (each shape is loaded once, before its STORE; PIVCHK reads unit segments, which no STORE writes). Result = fact_wr.
    // --fact-shared: one buffer on both ports, as the board host does (in-place, one BO; software simulation only: cosim copies each argument)
    fr = to_words(fact); fw = fr; log.assign(65 + 1 + (g.pivots.size() + 7) / 8 + 8, 0);
    m0_audit_reset();
    tapa::invoke(M0, bitstream, shared ? tapa::read_write_mmap<Word>(fw) : tapa::read_write_mmap<Word>(fr), tapa::read_write_mmap<Word>(fw), tapa::read_only_mmap<Word>(mw), tapa::read_only_mmap<Word>(cw),
                 tapa::read_only_mmap<Word>(dw), tapa::write_only_mmap<Word>(log), (uint32_t)mw.size(), (uint32_t)cw.size(), (uint32_t)dw.size(), (uint32_t)fw.size(), regs.pool_group_addrs, floor_bits, threshold ? 1u : 0u);
    if (g_m0_audit.fails) { audit_fail = true; std::printf("%s (run %d, %d violations)\n", g_m0_audit.first[0] ? g_m0_audit.first : "counter audit: violation (message lost)", run, g_m0_audit.fails.load()); }
  }
  if (cq) {   // error run: compare the LOG status and error positions with the golden (the image is not meaningful, ISA_v0.1 10.1)
    const Word h = log[0]; auto hw = [&](int k) { return h.range(32 * k + 31, 32 * k).to_uint(); };
    const bool ok = !audit_fail && !g.ok && (hw(0) & ~16u) == g.status && hw(6) == g.err_mem_pos && hw(7) == g.err_comp_pos && hw(10) == g.err_diag_pos;
    std::printf("m0 csim error run (%c word %ld := %08x): LOG status %u, positions MEMQ %d COMPQ %d DIAGQ %d; golden status %u, %d %d %d (%s) -> %s\n", cq, cw_pos, cw_val, hw(0), (int)hw(6), (int)hw(7), (int)hw(10),
                g.status, (int)g.err_mem_pos, (int)g.err_comp_pos, (int)g.err_diag_pos, g.error.c_str(), ok ? "M0 CSIM PASSED" : "M0 CSIM FAILED");
    return ok ? 0 : 1;
  }
  const std::vector<Word> want = to_words(g.image);
  size_t bad = 0, first = ~size_t(0);
  for (size_t i = 0; i < fw.size(); ++i) if (fw[i] != want[i]) {
    if (++bad <= 3) { const Word in = to_words(fact)[i]; std::printf("beat %zu differs\n  m0     ", i); for (int k = 15; k >= 0; --k) std::printf("%08x ", fw[i].range(32 * k + 31, 32 * k).to_uint());
      std::printf("\n  golden "); for (int k = 15; k >= 0; --k) std::printf("%08x ", want[i].range(32 * k + 31, 32 * k).to_uint());
      std::printf("\n  input  "); for (int k = 15; k >= 0; --k) std::printf("%08x ", in.range(32 * k + 31, 32 * k).to_uint()); std::printf("\n"); }
    if (first == ~size_t(0)) first = i; }
  const Word h = log[0]; auto hw = [&](int k) { return h.range(32 * k + 31, 32 * k).to_uint(); };
  // zero-pivot records: (column, kind), sorted
  const uint32_t nrec = hw(1); std::vector<std::pair<uint32_t, uint32_t>> kr, gr;
  for (uint32_t r = 0; r < nrec; ++r) { const ap_uint<64> x = log[65 + r / 8].range(64 * (r % 8) + 63, 64 * (r % 8)); kr.push_back({x.range(31, 0).to_uint(), x.range(63, 32).to_uint()}); }
  for (auto& p : g.pivots) gr.push_back({p.column, p.kind});
  std::sort(kr.begin(), kr.end()); std::sort(gr.begin(), gr.end());
  const bool cnt_ok = (hw(0) & ~16u) == (g.nonfinite ? 3u : 1u) && hw(2) == uint32_t(g.nonfinite) && hw(3) == g.ld && hw(4) == g.st && hw(5) == g.cp && hw(9) == g.dg && hw(11) == g.sr && hw(12) == g.pivchks;
  std::printf("m0 csim%s: %zu beats compared, %zu differ%s; zero-pivot records %u (golden %zu) %s; LOG status %u nonfinite %u LD %u ST %u CP %u DG %u SR %u PIVCHK %u (golden nonfinite %llu, %u %u %u %u %u %llu) %s\n",
              level == 1 ? " (L1, MEMQ only)" : "", fw.size(), bad, bad ? (" (first at beat " + std::to_string(first) + ")").c_str() : "", nrec, gr.size(), kr == gr ? "equal" : "DIFFER",
              hw(0), hw(2), hw(3), hw(4), hw(5), hw(9), hw(11), hw(12), (unsigned long long)g.nonfinite, g.ld, g.st, g.cp, g.dg, g.sr, (unsigned long long)g.pivchks, cnt_ok ? "ok" : "MISMATCH");
  if (perf) {
    auto pw = [&](int slot, int k) { return log[1 + slot].range(32 * k + 31, 32 * k).to_uint(); };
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
  // heartbeat ring (ISA_v0.1 10.2; slots 0-7 are overwritten by the performance block at the end): sequence numbers, cycles increasing, counters <= the finals,
  // queue positions < the queue lengths
  bool hb_ok = true; const uint32_t nhb = hw(8);
  { uint64_t last_t = 0; uint32_t shown = 0;
    for (uint32_t q = nhb > 64 ? nhb - 63 : 1; q <= nhb; ++q) { const uint32_t sl = q & 63; if (sl < 10) continue;   // slots 0-9: performance block (pool counters in 8, 9)
      auto hv = [&](int k) { return log[1 + sl].range(32 * k + 31, 32 * k).to_uint(); };
      const uint64_t t = (uint64_t(hv(2)) << 32) | hv(1);
      const bool ok1 = hv(0) == q && t > last_t && hv(3) <= g.ld && hv(4) <= g.st && hv(5) <= g.cp && hv(8) <= g.dg && hv(10) <= g.sr && hv(6) < mw.size() * 16 && hv(7) < cw.size() * 16 && hv(9) < dw.size() * 16;
      if (!ok1 && hb_ok) std::printf("heartbeat slot %u (seq %u) inconsistent: seq %u cycles %llu LD %u ST %u CP %u DG %u SR %u pos %u %u %u\n", sl, q, hv(0), (unsigned long long)t, hv(3), hv(4), hv(5), hv(8), hv(10), hv(6), hv(7), hv(9));
      hb_ok &= ok1; last_t = t;
      if (q == nhb) std::printf("heartbeats %u (status bit4 %u); last: seq %u cycles %llu LD %u ST %u CP %u DG %u SR %u MEMQ pos %u COMPQ pos %u DIAGQ pos %u\n", nhb, (hw(0) >> 4) & 1, hv(0), (unsigned long long)t, hv(3), hv(4), hv(5), hv(8), hv(10), hv(6), hv(7), hv(9));
      ++shown; }
    if (nhb && !shown) std::printf("heartbeats %u (status bit4 %u); all in slots 0-9 (overwritten by the performance block)\n", nhb, (hw(0) >> 4) & 1);
    if (((hw(0) >> 4) & 1) != (nhb > 64 ? 1u : 0u)) { std::printf("status bit4 %u with %u heartbeats\n", (hw(0) >> 4) & 1, nhb); hb_ok = false; } }
  const bool ok = !bad && kr == gr && cnt_ok && hb_ok && !audit_fail;
  std::printf(ok ? "M0 CSIM PASSED\n" : "M0 CSIM FAILED\n");
  return ok ? 0 : 1;
}
