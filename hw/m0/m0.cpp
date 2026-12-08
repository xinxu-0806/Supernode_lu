// m0.cpp — M0 kernel (docs/TASK_M0.md step 2): one cluster executing the three ISA_v0.2 streams (docs/ISA_v0.1.md + docs/ISA_v0.2_DELTA.md),
// results bit-identical to the golden (tools/golden). Derived from hw/shell_v0/shell.cpp (pool, array, fetch).
//
// Tasks: Fetch x 3 (MEMQ, COMPQ, DIAGQ), Sched (LD / ST / CP / DG / SR), MemDecode (MEMQ decode and waits) -> MemLoad (LOAD, PIVCHK read) / MemStore
// (STORE, PIVCHK write), PoolGroup x 2, CompEngine (COMPQ decode and waits) -> ArrayReq (addresses) -> ArrayExec (16 x 16 multipliers, 16 adder trees;
// subtract mode for APPLY, write mode for TRSM), SrcBuf (4096 vectors, statically allocated by the planner), Diag (DIAGQ decode and waits, LU, two
// triangular inverses, zero pivots), Log.
//  * There is no implicit drain (ISA_v0.2): CompEngine issues the next instruction while the previous one's writes are still landing; ArrayExec reports
//    CP in instruction order once every write of the instruction is acknowledged; reads that need earlier writes carry explicit CP waits.
//  * The inverse ring buffer is the FIFO `inv` from Diag to ArrayExec (R = 8 slots of 32 vectors): TRSM k takes the vectors of DIAG k, in order.
//  * MemLoad and MemStore use two FACT ports (fact_rd, fact_wr) so that each task owns its async_mmap. They may be separate buffers holding the same image
//    (cosim, board): no read in a run depends on a write of the same run; the result is fact_wr.
// The floating-point primitives follow docs/ARITH_ORDER.md section 2 (sign-preserving DAZ/FTZ, round to nearest even, canonical NaN); in the software
// simulation the rules are applied explicitly, in hardware they are the Xilinx FP IP.
#define AP_INT_MAX_W 2048   // pool store request (1060 bits) and tag (1043 bits)
#include <ap_int.h>
#include <cstdint>
#include <tapa.h>
#if !defined(__SYNTHESIS__) && defined(M0_DEBUG)
#include <cstdio>
#define DBG(...) std::fprintf(stderr, __VA_ARGS__)
#else
#define DBG(...)
#endif

#ifndef __SYNTHESIS__
// Software simulation only: random stalls (tb_m0 --stall SEED[:DEN]). Every loop of every task calls M0_JITTER(); with a seed set, about 1 call in DEN sleeps
// 20-500 us (1 in 16 DEN also yields), so that the tasks drift against each other and every ordering the hardware allows shows up (the deterministic part is the
// per-call-site sequence of stalls; the thread scheduling of the host is not). Without a seed (default) the call costs one load and a branch.
#include <chrono>
#include <thread>
int g_m0_stall_seed = 0, g_m0_stall_den = 2048;
static inline void m0_jitter(unsigned site) {
  if (!g_m0_stall_seed) return;
  static thread_local uint64_t st[512]; static thread_local bool init[512];
  uint64_t& x = st[site & 511];
  if (!init[site & 511]) { x = (uint64_t(g_m0_stall_seed) * 0x9E3779B97F4A7C15ull) ^ (uint64_t(site + 1) * 0xD1B54A32D192ED03ull); init[site & 511] = true; }
  x ^= x << 13; x ^= x >> 7; x ^= x << 17;
  const uint64_t r = (x >> 11) % uint64_t(g_m0_stall_den);
  if (r == 0) std::this_thread::sleep_for(std::chrono::microseconds(20 + (x >> 40) % 480));
  else if (r < 16) std::this_thread::yield();
}
#define M0_JITTER() m0_jitter(__COUNTER__)
// Counter audit (software simulation only): an oracle that does not depend on timing luck. Every request a counter event stands for is counted when it is
// issued (AUD_ISSUE: group g, pool client c; the source buffer is group 2, client 0; FACT writes are group 3, client 0) and when the pool / source buffer serves it (AUD_DONE, in the memory task).
// An event (LD, SR, DG, CP) asserts that everything it covers was served: AUD_EXPECT(what, g, c, count) = served(g, c) >= count. A violation is recorded and
// tb_m0 fails the run. A counter event reported too early (the mutants of docs/M0_STOP_C_REPORT.md) is caught at the event, not by a wrong result later.
#include <atomic>
#include <cstdio>
struct M0Audit { std::atomic<uint64_t> iss[4][8], done[4][8]; std::atomic<int> fails; char first[256]; };
M0Audit g_m0_audit; extern const unsigned g_m0_audit_size = sizeof(M0Audit);   // tb_m0 declares the same struct and compares sizes
void m0_audit_reset() { for (auto& r : g_m0_audit.iss) for (auto& x : r) x = 0; for (auto& r : g_m0_audit.done) for (auto& x : r) x = 0; g_m0_audit.fails = 0; g_m0_audit.first[0] = 0; }
static inline void m0_aud_fail(const char* what, int g, int c, uint64_t have, uint64_t need) {
  if (g_m0_audit.fails++ == 0) std::snprintf(g_m0_audit.first, sizeof g_m0_audit.first, "counter audit: %s reported with group %d client %d served %llu < %llu", what, g, c, (unsigned long long)have, (unsigned long long)need);
  if (g_m0_audit.fails == 1) std::fprintf(stderr, "AUDIT FAILURE (first): %s\n", g_m0_audit.first);   // at once: a violation can be followed by a hang (e.g. a full ack FIFO)
}
#define AUD_ISSUE(g, c) (++g_m0_audit.iss[g][c])
#define AUD_DONE(g, c) (++g_m0_audit.done[g][c])
#define AUD_DONE_HITS(g, hit) do { for (int c_ = 0; c_ < 7; ++c_) if ((hit)[c_]) AUD_DONE(g, c_); } while (0)   // the retire tasks: one AUD_DONE per served client
// pool answer order (link8: PoolRetire takes the store answers ahead into one register per store): the arbiter numbers its tags and records, per store,
// the tag of each request; the retire task takes that record with each answer it reads and checks at the use that the answer belongs to the tag in hand
// (no answer lost, none used twice, in order). An answer read while the register is full would be a bug as well (checked at the read).
#include <deque>
#include <mutex>
struct M0PoolSeq { std::mutex m; std::deque<uint64_t> q[2][3]; uint64_t tags[2] = {0, 0}; };
M0PoolSeq g_m0_pseq;
#define PSEQ_DECL uint64_t pid1_ = 0, pid2_ = 0, ptag_ = 0;
#define PSEQ_ISSUE(g, to1, to2) do { std::lock_guard<std::mutex> l_(g_m0_pseq.m); const uint64_t k_ = g_m0_pseq.tags[g]++; \
  if (to1) g_m0_pseq.q[g][1].push_back(k_); if (to2) g_m0_pseq.q[g][2].push_back(k_); } while (0)
#define PSEQ_GOT(g, st, held, id) do { if (held) m0_aud_fail("pool answer read into a full register", g, st, 0, 1); std::lock_guard<std::mutex> l_(g_m0_pseq.m); \
  if (g_m0_pseq.q[g][st].empty()) m0_aud_fail("pool answer without a request", g, st, 0, 1); else { id = g_m0_pseq.q[g][st].front(); g_m0_pseq.q[g][st].pop_front(); } } while (0)
#define PSEQ_USE(g, n1, n2) do { if ((n1) && pid1_ != ptag_) m0_aud_fail("pool answer of store 1 for another tag", g, 1, pid1_, ptag_); \
  if ((n2) && pid2_ != ptag_) m0_aud_fail("pool answer of store 2 for another tag", g, 2, pid2_, ptag_); ++ptag_; } while (0)
// bresp (SrcBuf -> ArrayExec) occupancy: answers written - answers read; the highest value is printed at the end of the program (link8 bound: 128 + 4, M0)
struct M0BrespOcc { std::atomic<uint64_t> wr{0}, rd{0}, max{0}; ~M0BrespOcc() { std::fprintf(stderr, "bresp max occupancy %llu\n", (unsigned long long)max.load()); } };
M0BrespOcc g_m0_bresp;
#define BRESP_PUT() do { const uint64_t o_ = ++g_m0_bresp.wr - g_m0_bresp.rd.load(); uint64_t m_ = g_m0_bresp.max.load(); while (o_ > m_ && !g_m0_bresp.max.compare_exchange_weak(m_, o_)) {} } while (0)
#define BRESP_GET() (++g_m0_bresp.rd)
#define AUD_ALL(what, g, c) do { const uint64_t d_ = g_m0_audit.done[g][c], i_ = g_m0_audit.iss[g][c]; if (d_ < i_) m0_aud_fail(what, g, c, d_, i_); } while (0)
#define AUD_EXPECT(what, g, c, need) do { const uint64_t d_ = g_m0_audit.done[g][c], n_ = (need); if (d_ < n_) m0_aud_fail(what, g, c, d_, n_); } while (0)
// a free-running pipeline must never find its output stream full (the credits guarantee it): software simulation checks it at every write
#define CREDIT_CHECK(S, g) do { if ((S).full()) m0_aud_fail("credit: output stream full", g, 9, 0, 1); } while (0)
#else
#define CREDIT_CHECK(S, g)
#define M0_JITTER()
#define AUD_ISSUE(g, c)
#define AUD_DONE(g, c)
#define PSEQ_DECL
#define PSEQ_ISSUE(g, to1, to2)
#define PSEQ_GOT(g, st, held, id)
#define PSEQ_USE(g, n1, n2)
#define BRESP_PUT()
#define BRESP_GET()
#define AUD_DONE_HITS(g, hit)   // no loop at all in synthesis: an empty, not unrolled 7-iteration loop kept PoolRetire0/1 from pipelining (1 tag per 4 cycles, link8)
#define AUD_ALL(what, g, c)
#define AUD_EXPECT(what, g, c, need)
#endif
using Word = ap_uint<512>;                 // one pool address = one vector of 16 FP32 = one 64-byte HBM beat
using U32 = ap_uint<32>;
#ifndef M0_HB_SHIFT
#define M0_HB_SHIFT 20   // heartbeat every 2^M0_HB_SHIFT cycles (ISA_v0.1 10.2); smaller for tests (build.sh: -DM0_HB_SHIFT=...)
#endif
constexpr uint32_t kHbPosMagic = 0x504F5321u;   // lane 15 of a queue-position word on a unit's perf stream ("POS!"; the final perf word has another lane 15)
#define HB_POS(PERF, POS) do { Word p_ = 0; p_.range(31, 0) = (POS); p_.range(511, 480) = kHbPosMagic; (void)(PERF).try_write(p_); } while (0)   // never blocks
// the 64-deep FIFOs of the top are 128 deep: TAPA builds FIFOs below 128 entries from SRL32 cascades, and the router left one pin of such a cascade
// unroutable in links 3 and 4 (rresp0, bresp; floorplan relays add their grace period to the depth). At 128 TAPA uses BRAM (docs/TOOLCHAIN_NOTES.md 15)
constexpr int kDeepFifo = 128;
#ifndef M0_ACK_FIFO
#define M0_ACK_FIFO 128   // link6: >= the write credits (BRAM)
#endif
constexpr int kAckFifo = M0_ACK_FIFO;   // the array's write-ack FIFOs (1 bit): at most kOutCredits acks are ever outstanding, so they never fill
using Cnt = ap_uint<162>;
using FinalCnt = ap_uint<162 + 128>;   // Sched -> Log: counter snapshots (end bit 0) and the final counts (end bit 1) with the error info {DIAGQ pos, COMPQ pos, MEMQ pos, status} in [289:162]                  // {abort[161], end[160], SR[159:128], DG[127:96], CP[95:64], ST[63:32], LD[31:0]}; end: Sched's last snapshot (consumers drain up to it);
                                           // abort: a queue reported an error, every queue goes to END (ISA_v0.1 10.1)
using ErrRec = ap_uint<64>;                // error report of a decoder: [7:0] LOG status bits (4 illegal opcode / reserved bit / reserved counter, 8 out of range), [63:32] word position
using PoolWr = ap_uint<20 + 512>;          // {data, offset}
using ArmCmd = ap_uint<128>;
using Meta = ap_uint<64>;
using CpMark = ap_uint<97>;              // ArrayExec -> CpTrack at each instruction end: {queue end[96], source-buffer writes[95:64], group 1[63:32], group 0[31:0]} issued so far
using PivRaw = ap_uint<512 + 32 + 5 + 1>;   // MemLoad -> PivCalc per PIVCHK beat: {end[549], valid lanes[548:544], column of lane 0[543:512], the 16 FP32 values[511:0]}
using PivKinds = ap_uint<65>;           // MemLoad -> PivRec per PIVCHK beat: {end[64], column of lane 0[63:32], 2-bit kind of each of the 16 lanes[31:0]}
using Rec = ap_uint<64>;                   // zero-pivot record {kind[63:32], column[31:0]}; kind 0 = end of the producer's records

constexpr unsigned kBankAddrs = 32768, kBank4Addrs = 16384;   // a pool group = 3 stores x (32768 + 16384) addresses = 147,456 (POOL_ADDR = 294,912)
constexpr unsigned kGroupAddrs = 3 * (kBankAddrs + kBank4Addrs);   // floorplan 2026-12-02: 5 x 32768 (327,680) needs 320 URAM per group = a whole SLR, no feasible region
                                                                 // (TASK_M0 6: fall back to 294,912; 288 URAM per group)
constexpr unsigned kSrcBufAddrs = 4096;
#ifndef M0_CREDITS
#define M0_CREDITS 128   // link6 (DECISIONS 2026-12-07): floorplanned sherman3 cosim, 32 -> 128 read credits and 56 -> 120 write credits: 1,324,327 -> 1,102,987 cycles
#endif
constexpr unsigned kCredits = M0_CREDITS;   // outstanding pool requests per client (<= the response FIFOs' depth, kDeepFifo)

// ---------------- helpers ----------------
// bit casts (union; inlined)
// a macro, not a function: TAPA marks helper functions noinline, and a by-reference Word updated by 16 such calls is a serial chain (16 x ~1.2 ns): ArrayExec's
// pipeline got 17 stages deeper and MemLoad's PIVCHK loop was 31 ns (docs/TOOLCHAIN_NOTES.md 14)
// bit casts as macros (statement expressions). As functions TAPA marks them noinline and HLS shares ONE instance between call sites: with several callers in Diag
// (the pivot rule, the non-finite counts) the shared fbits returned the wrong operand and every pivot looked like zero (cosim 2026-12-02, same as 2026-12-01)
#define fbits(F) ({ union { uint32_t u_; float f_; } x_; x_.f_ = (F); x_.u_; })
#define ffrom(U) ({ union { uint32_t u_; float f_; } x_; x_.u_ = (U); x_.f_; })
#define lane_f(V, K) ({ union { uint32_t u_; float f_; } x_; x_.u_ = (V).range(32 * (K) + 31, 32 * (K)).to_uint(); x_.f_; })
#define SET_LANE(V, K, F) do { union { uint32_t u; float f; } x_; x_.f = (F); (V).range(32 * (K) + 31, 32 * (K)) = x_.u; } while (0)
#define popc16(M) ({ const ap_uint<16> m_ = (M); unsigned c_ = 0; for (int i_ = 0; i_ < 16; ++i_) { _Pragma("HLS unroll") c_ += m_[i_]; } c_; })   // macro: see fbits
#ifndef __SYNTHESIS__
static float fl(float x) { uint32_t u = fbits(x); if ((u & 0x7F800000u) == 0) u &= 0x80000000u; else if ((u & 0x7FFFFFFFu) > 0x7F800000u) u = 0x7FC00000u; return ffrom(u); }
static float fadd(float a, float b) { volatile float r = fl(a) + fl(b); return fl(r); }
static float fsub(float a, float b) { volatile float r = fl(a) - fl(b); return fl(r); }
static float fmul(float a, float b) { volatile float r = fl(a) * fl(b); return fl(r); }
static float fdiv(float a, float b) { volatile float r = fl(a) / fl(b); return fl(r); }
#define FMUL_I(a, b) fmul(a, b)
#define FADD_I(a, b) fadd(a, b)
#define FSUB_I(a, b) fsub(a, b)
#define FDIV_I(a, b) fdiv(a, b)
#define FMUL_V(v, a, b) const float v = FMUL_I(a, b)
#define FADD_V(v, a, b) const float v = FADD_I(a, b)
#define FSUB_V(v, a, b) const float v = FSUB_I(a, b)
#else
// floating-point operator bindings for the latency sweep (TASK_M0 1.4; hw/m0/fp_sweep, docs/M0_STOP_C_REPORT.md): build.sh synth with FP_CFLAGS="-DFP_ADD_IMPL=fabric -DFP_ADD_LAT=3
// -DFP_MUL_IMPL=maxdsp -DFP_MUL_LAT=3 -DFP_DIV_LAT=..." (no flag: the HLS default for each operator)
// selected configuration (docs/M0_STOP_C_REPORT.md, hw/m0/fp_sweep): adders and subtractors in fabric with 3 stages, multipliers in medium-usage DSP with 3 stages;
// -DFP_HLS_DEFAULT keeps the HLS default of every operator (7-stage DSP adders, 4-stage multipliers); -DFP_ADD_IMPL=... etc. override single values
#if !defined(FP_HLS_DEFAULT) && !defined(FP_ADD_IMPL)
#define FP_ADD_IMPL fabric
#define FP_ADD_LAT 3
#endif
#if !defined(FP_HLS_DEFAULT) && !defined(FP_MUL_IMPL)
#define FP_MUL_IMPL meddsp
#define FP_MUL_LAT 3
#endif
#define M0_PRAGMA2_(x) _Pragma(#x)
#define M0_PRAGMA_(x) M0_PRAGMA2_(x)   // two levels: the arguments are macro-expanded (FP_SUB_IMPL -> FP_ADD_IMPL -> fabric) before they are stringified
#if defined(FP_ADD_IMPL) && defined(FP_ADD_LAT)
#define M0_BIND_ADD(r) M0_PRAGMA_(HLS bind_op variable = r op = fadd impl = FP_ADD_IMPL latency = FP_ADD_LAT)
#else
#define M0_BIND_ADD(r)
#endif
#if defined(FP_ADD_IMPL) && defined(FP_ADD_LAT)
#ifndef FP_SUB_IMPL
#define FP_SUB_IMPL FP_ADD_IMPL
#endif
#ifndef FP_SUB_LAT
#define FP_SUB_LAT FP_ADD_LAT
#endif
#define M0_BIND_SUB(r) M0_PRAGMA_(HLS bind_op variable = r op = fsub impl = FP_SUB_IMPL latency = FP_SUB_LAT)   // fsub is its own operator: bind_op op = fadd does not reach it
#else
#define M0_BIND_SUB(r)
#endif
#if defined(FP_MUL_IMPL) && defined(FP_MUL_LAT)
#define M0_BIND_MUL(r) M0_PRAGMA_(HLS bind_op variable = r op = fmul impl = FP_MUL_IMPL latency = FP_MUL_LAT)
#else
#define M0_BIND_MUL(r)
#endif
static float fadd(float a, float b) { float r = a + b; M0_BIND_ADD(r); return r; }
static float fsub(float a, float b) { float r = a - b; M0_BIND_SUB(r); return r; }
static float fmul(float a, float b) { float r = a * b; M0_BIND_MUL(r); return r; }
static float fdiv(float a, float b) { return a / b; }
// operators for the array datapath inline (no function call: TAPA marks every function noinline, and a call costs two extra pipeline stages per operator, 5 states for a
// 3-stage multiplier, 6 operators in series; docs/TOOLCHAIN_NOTES.md 14). The binding pragma needs a named variable in the enclosing function: FMUL_V / FADD_V / FSUB_V
// declare it and bind it (statement expressions did not take the pragma)
#define FMUL_I(a, b) ((a) * (b))
#define FADD_I(a, b) ((a) + (b))
#define FSUB_I(a, b) ((a) - (b))
#define FDIV_I(a, b) ((a) / (b))
#define FMUL_V(v, a, b) const float v = FMUL_I(a, b); M0_BIND_MUL(v)
#define FADD_V(v, a, b) const float v = FADD_I(a, b); M0_BIND_ADD(v)
#define FSUB_V(v, a, b) const float v = FSUB_I(a, b); M0_BIND_SUB(v)
#endif
// zero-pivot rule (SPEC 4.3) on the bits: flush (DAZ, sign kept), then kind 2 = non-finite (kept, NaN not canonicalised), kind 1 = replaced by
// copysign(floor, p) (exact +-0, or |p| < floor in threshold mode), 0 = kept. One bit cast in, one out, no nested helpers: HLS shared one fbits instance
// between pivot_rule and a nested flush_only and fed it the wrong operand (every pivot became 0; cosim 2026-12-01, docs/TOOLCHAIN_NOTES.md 12)
#define PIVOT_RULE_BITS(U, KIND, FLOOR, THR) do { \
    const uint32_t raw_ = (U), mag_ = raw_ & 0x7FFFFFFFu, sgn_ = raw_ & 0x80000000u, fl_ = (FLOOR) & 0x7FFFFFFFu; \
    const bool den_ = (raw_ & 0x7F800000u) == 0;            /* +-0 and subnormals: flushed to +-0, which the rule replaces */ \
    const bool nf_ = (raw_ & 0x7F800000u) == 0x7F800000u;   /* inf, NaN: kept, kind 2 */ \
    const bool rep_ = den_ || ((THR) && mag_ < fl_);        /* all conditions in parallel from the raw bits (a serial flush -> compare chain was 3.7 ns) */ \
    (KIND) = nf_ ? 2 : rep_ ? 1 : 0; \
    (U) = rep_ ? (fl_ | sgn_) : raw_; \
  } while (0)
// a macro, not a function: TAPA marks every helper function noinline (pragma HLS inline is ignored), and HLS then shares one instance between the 16 lanes of
// MemLoad's PIVCHK loop and chains the 16 calls in one state (31 ns); a macro is 16 independent copies of the logic
static float pivot_rule(float raw, uint32_t floor_bits, bool threshold, unsigned& kind) {
  uint32_t u = fbits(raw);
  PIVOT_RULE_BITS(u, kind, floor_bits, threshold);
  return ffrom(u);
}
// the adder tree, ((p0+p1)+(p2+p3))+((p4+p5)+(p6+p7)) ... as in tree16 below; declares and binds one variable per adder
#define TREE16_V(T, P) \
    FADD_V(T##_a0, (P)[0], (P)[1]); FADD_V(T##_a1, (P)[2], (P)[3]); FADD_V(T##_a2, (P)[4], (P)[5]); FADD_V(T##_a3, (P)[6], (P)[7]); \
    FADD_V(T##_a4, (P)[8], (P)[9]); FADD_V(T##_a5, (P)[10], (P)[11]); FADD_V(T##_a6, (P)[12], (P)[13]); FADD_V(T##_a7, (P)[14], (P)[15]); \
    FADD_V(T##_b0, T##_a0, T##_a1); FADD_V(T##_b1, T##_a2, T##_a3); FADD_V(T##_b2, T##_a4, T##_a5); FADD_V(T##_b3, T##_a6, T##_a7); \
    FADD_V(T##_c0, T##_b0, T##_b1); FADD_V(T##_c1, T##_b2, T##_b3); FADD_V(T, T##_c0, T##_c1)
static float tree16(const float p[16]) {
#pragma HLS inline
  const float a0 = fadd(p[0], p[1]), a1 = fadd(p[2], p[3]), a2 = fadd(p[4], p[5]), a3 = fadd(p[6], p[7]), a4 = fadd(p[8], p[9]), a5 = fadd(p[10], p[11]), a6 = fadd(p[12], p[13]), a7 = fadd(p[14], p[15]);
  const float b0 = fadd(a0, a1), b1 = fadd(a2, a3), b2 = fadd(a4, a5), b3 = fadd(a6, a7);
  return fadd(fadd(b0, b1), fadd(b2, b3));
}
#define cnt_of(C, ID) ((C).range(32 * (ID) + 31, 32 * (ID)).to_uint())   // macro: see fbits
// wait until every "counter >= value" holds (ISA_v0.1 3: [31:29] counter id, [28:0] value); counters arrive as snapshots from Sched
// returns true when Sched reported an abort instead
static bool wait_counters(tapa::istream<Cnt>& cnt, Cnt& latest, const U32* w, int nw) {
WAIT:
  for (;;) {
    M0_JITTER();
    if (latest[161]) return true;
    bool ok = true;
    for (int k = 0; k < 2; ++k) if (k < nw) { const unsigned c = w[k] >> 29; const uint32_t v = (w[k] & 0x1FFFFFFFu).to_uint(); ok = ok && c < 5 && cnt_of(latest, c) >= v; }
    if (ok) return false;
    latest = cnt.read();
  }
}
// ---- performance counters (docs/ISA_v0.2_DELTA.md section 6): a Timer task counts cycles and answers requests (one token in, the cycle count out); the units
// that wait on counters (MemDecode, CompEngine, Diag) time their blocked waits and report them per counter. The time after a wait is requested without
// waiting for the answer (it is read at the next wait or at the end of the unit), so the instrumentation does not delay the unit.
struct WaitAcc {   // cycles blocked per counter id (LD, ST, CP, DG, SR), number of blocked waits, one pending time request
  uint32_t cyc[5]; uint32_t nblocked; bool pend; uint32_t t0; unsigned id;
  bool pw;   // DiagFront: a pending (start, end) pair of time requests of a blocked wait (both answers read later)
  bool pc; uint32_t busy;   // Diag: a pending (start, end) pair of compute time requests, and the summed compute cycles
  uint32_t b_rd, b_lu, b_inv;   // Diag: compute split by phase (block read, LU, the two inverses; the rest = write-back and acks), from three time requests in between
};
static void wacc_init(WaitAcc& a) { for (int i = 0; i < 5; ++i) a.cyc[i] = 0; a.nblocked = 0; a.pend = false; a.t0 = 0; a.id = 0; a.pc = false; a.pw = false; a.busy = 0; a.b_rd = 0; a.b_lu = 0; a.b_inv = 0; }
static void wacc_resolve(WaitAcc& a, tapa::istream<uint32_t>& rs) {   // the answers come back in the order of the requests: the wait's t1, then the compute start and end
  if (a.pw) { const uint32_t t0 = rs.read(); const uint32_t t1 = rs.read(); a.cyc[a.id] += t1 - t0; a.pw = false; }
  if (a.pend) { const uint32_t t1 = rs.read(); a.cyc[a.id] += t1 - a.t0; a.pend = false; }
  if (a.pc) { const uint32_t ts = rs.read(), tr = rs.read(), tl = rs.read(), ti = rs.read(), te = rs.read();
    a.busy += te - ts; a.b_rd += tr - ts; a.b_lu += tl - tr; a.b_inv += ti - tl; a.pc = false; }
}
// request the time and wait for the answer. The answer is read in a spin loop: a plain `rq.write(true); rs.read();` was scheduled with the read first (no data dependence
// between the two streams), the unit waited for an answer to a request it had not sent, and Timer waited for the request: RTL deadlock (cosim 2026-12-02). A loop is a
// barrier for the scheduler, the write stays in front of it.
static uint32_t tm_now(tapa::ostream<bool>& rq, tapa::istream<uint32_t>& rs) {
  rq.write(true);
  uint32_t t = 0; bool got = false;
TMW:
  while (!got) { got = rs.try_read(t); }
  return t;
}
static bool wait_counters_p(tapa::istream<Cnt>& cnt, Cnt& latest, const U32* w, int nw, WaitAcc& a, tapa::ostream<bool>& rq, tapa::istream<uint32_t>& rs) {
  wacc_resolve(a, rs);
  bool ok = true; unsigned bind = 5;
  for (int k = 1; k >= 0; --k) if (k < nw) { const unsigned c = w[k] >> 29; const uint32_t v = (w[k] & 0x1FFFFFFFu).to_uint(); if (!(c < 5 && cnt_of(latest, c) >= v)) { ok = false; bind = c; } }
  if (latest[161] || ok || bind > 4) return wait_counters(cnt, latest, w, nw);
  a.t0 = tm_now(rq, rs); a.id = bind; ++a.nblocked;
  const bool r = wait_counters(cnt, latest, w, nw);
  rq.write(true); a.pend = true;   // t1 is read later
  return r;
}
static Word perf_word(const uint32_t* v) { Word o = 0; for (int i = 0; i < 16; ++i) o.range(32 * i + 31, 32 * i) = v[i]; return o; }

// header word and waits of an instruction, with the checks every queue shares (ISA_v0.1 3, 10.1). Returns the status bits of a decode error (0: none).
static unsigned read_head(tapa::istream<U32>& words, uint32_t& nwords, U32& w0, U32* wt) {
  w0 = words.read(); ++nwords;
  const unsigned op = w0 >> 28, nw = (w0 >> 26) & 3; unsigned bad = 0;
  if (nw == 3) return 4;
  if (op == 0 && (w0 & 0x03FFFFFFu) != 0) bad = 4;
  if (op != 0 && w0[25]) bad = 4;
  for (unsigned k = 0; k < 2; ++k) if (k < nw) {
    wt[k] = words.read(); ++nwords;
    if (!bad && (wt[k] >> 29) >= 5) bad = 4; else if (!bad && (wt[k] & 0x1FFFFFFFu) == 0) bad = 8;
  }
  return bad;
}
// pick up an abort raised by another queue without blocking
static void poll(tapa::istream<Cnt>& cnt, Cnt& latest) { Cnt c; if (cnt.try_read(c)) latest = c; }

// after END (or an error): consume the rest of the stream (Fetch delivers every word of every beat)
static void drain_words(tapa::istream<U32>& words, uint32_t consumed, uint32_t beats) {
  for (; consumed < beats * 16; ++consumed) words.read();
}
// after the queue's work: consume counter snapshots up to Sched's end marker, so that no FIFO keeps leftovers between invocations
// `after` is a value that depends on the unit's finish function (always 0 at run time): HLS orders stream operations of different streams only by data dependences, and
// without it scheduled the unit's end markers AFTER this call, which waits for Sched's end marker, which waits for those markers: a deadlock in the RTL (cosim 2026-12-02)
static void drain_counters(tapa::istream<Cnt>& cnt, uint32_t after) {
  for (;;) { const Cnt c = cnt.read(); if (c[160] && after == 0) break; }
}

// ---------------- instruction fetch: 64-byte beats -> 32-bit words ----------------
void Fetch(tapa::async_mmap<Word>& q, uint32_t beats, tapa::ostream<U32>& words) {
  uint32_t issued = 0, received = 0; Word cur = 0; int left = 0;
FETCH:
  while (received < beats || left > 0) {
#pragma HLS pipeline II = 1
    M0_JITTER();
    if (issued < beats && !q.read_addr.full()) { q.read_addr.write(issued); ++issued; }
    if (left > 0) {
      if (!words.full()) { words.write(cur.range(31, 0)); cur >>= 32; --left; }
    } else if (received < beats) {
      Word b; if (q.read_data.try_read(b)) { cur = b; left = 16; ++received; }
    }
  }
}

// ---------------- Sched: five counters, snapshots to the three decoders ----------------
void Sched(tapa::istream<bool>& ev_ld, tapa::istream<bool>& ev_st, tapa::istream<bool>& ev_sr, tapa::istream<bool>& ev_cp, tapa::istream<bool>& ev_dg,
           tapa::istream<bool>& load_done, tapa::istream<bool>& store_done, tapa::istream<bool>& exec_done, tapa::istream<bool>& diag_done,
           tapa::istream<ErrRec>& err_m, tapa::istream<ErrRec>& err_c, tapa::istream<ErrRec>& err_d,
           tapa::ostream<Cnt>& to_mem, tapa::ostream<Cnt>& to_comp, tapa::ostream<Cnt>& to_diag, tapa::ostream<FinalCnt>& final_cnt) {
  uint32_t ld = 0, st = 0, sr = 0, cp = 0, dg = 0; bool dl = false, ds = false, de = false, dd = false, dm = true, dc = true, dq = true;
  bool abort = false; ap_uint<8> status = 0; uint32_t pm = 0xFFFFFFFFu, pc = 0xFFFFFFFFu, pd = 0xFFFFFFFFu; bool dl_ = true;   // dl_: Log's heartbeat snapshot is stale
SCHED:
  while (!(dl && ds && de && dd)) {
#pragma HLS pipeline II = 1
    M0_JITTER();
    bool e;
    if (ev_ld.try_read(e)) { ++ld; dm = dc = dq = dl_ = true; }
    if (ev_st.try_read(e)) { ++st; dm = dc = dq = dl_ = true; }
    if (ev_sr.try_read(e)) { ++sr; dm = dc = dq = dl_ = true; }
    if (ev_cp.try_read(e)) { ++cp; dm = dc = dq = dl_ = true; }
    if (ev_dg.try_read(e)) { ++dg; dm = dc = dq = dl_ = true; }
    if (!dl && load_done.try_read(e)) dl = true;
    if (!ds && store_done.try_read(e)) ds = true;
    if (!de && exec_done.try_read(e)) de = true;
    if (!dd && diag_done.try_read(e)) dd = true;
    ErrRec er;
    if (err_m.try_read(er)) { status |= er.range(7, 0); if (pm == 0xFFFFFFFFu) pm = er.range(63, 32).to_uint(); abort = true; dm = dc = dq = true; }
    else if (err_c.try_read(er)) { status |= er.range(7, 0); if (pc == 0xFFFFFFFFu) pc = er.range(63, 32).to_uint(); abort = true; dm = dc = dq = true; }
    else if (err_d.try_read(er)) { status |= er.range(7, 0); if (pd == 0xFFFFFFFFu) pd = er.range(63, 32).to_uint(); abort = true; dm = dc = dq = true; }
    const Cnt c = (Cnt(abort ? 1 : 0) << 161) | (Cnt(sr) << 128) | (Cnt(dg) << 96) | (Cnt(cp) << 64) | (Cnt(st) << 32) | Cnt(ld);
    if (dm && to_mem.try_write(c)) dm = false;
    if (dc && to_comp.try_write(c)) dc = false;
    if (dq && to_diag.try_write(c)) dq = false;
    if (dl_ && final_cnt.try_write(FinalCnt(c & ~(Cnt(1) << 160)))) dl_ = false;   // heartbeat snapshot (end bit 0); never blocks
  }
  // every producer writes its last event before its done flag: drain what is still queued
  bool e;
  while (ev_ld.try_read(e)) ++ld;
  while (ev_st.try_read(e)) ++st;
  while (ev_sr.try_read(e)) ++sr;
  while (ev_cp.try_read(e)) ++cp;
  while (ev_dg.try_read(e)) ++dg;
  const Cnt fin = (Cnt(sr) << 128) | (Cnt(dg) << 96) | (Cnt(cp) << 64) | (Cnt(st) << 32) | Cnt(ld);
  to_mem.write(fin | (Cnt(1) << 160)); to_comp.write(fin | (Cnt(1) << 160)); to_diag.write(fin | (Cnt(1) << 160));
  const ap_uint<128> ei = (ap_uint<128>(pd) << 96) | (ap_uint<128>(pc) << 64) | (ap_uint<128>(pm) << 32) | ap_uint<128>(status);
  final_cnt.write((FinalCnt(ei) << 162) | FinalCnt(fin | (Cnt(1) << 160)));   // the final counts (end bit set) with the error info
}

// ---------------- MEMQ: decode and waits, then LOAD / PIVCHK-read to MemLoad and STORE / PIVCHK-write to MemStore, in order ----------------
// MemCmd: [1:0] kind (0 end, 1 LOAD / STORE, 2 PIVCHK) | [6:2] w | [26:7] n_vec or n | [58:27] hbm | [78:59] pool | [110:79] col0
using MemCmd = ap_uint<128>;
// end markers, the unit's performance word and its end time; returns the time (see drain_counters)
static uint32_t md_finish(tapa::ostream<MemCmd>& to_load, tapa::ostream<MemCmd>& to_store, WaitAcc& wa, tapa::ostream<bool>& rq, tapa::istream<uint32_t>& rs, tapa::ostream<Word>& perf, uint32_t ninstr) {
  to_load.write(0); to_store.write(0);
  wacc_resolve(wa, rs); const uint32_t t_end = tm_now(rq, rs);
  uint32_t v[16] = {wa.cyc[0], wa.cyc[1], wa.cyc[2], wa.cyc[3], wa.cyc[4], wa.nblocked, t_end, ninstr, 0, 0, 0, 0, 0, 0, 0, 0}; perf.write(perf_word(v));
  return t_end;
}
void MemDecode(tapa::istream<U32>& words, tapa::istream<Cnt>& cnt, tapa::ostream<MemCmd>& to_load, tapa::ostream<MemCmd>& to_store, tapa::ostream<ErrRec>& err,
               tapa::ostream<bool>& rq, tapa::istream<uint32_t>& rs, tapa::ostream<Word>& perf, uint32_t beats, uint32_t fact_beats, uint32_t group_addrs) {
  Cnt latest = 0; uint32_t nwords = 0; WaitAcc wa; wacc_init(wa); uint32_t ninstr = 0;
MEMQ:
  for (;;) {
    M0_JITTER();
    poll(cnt, latest); if (latest[161]) break;
    const uint32_t pos = nwords; U32 w0, wt[2] = {0, 0}; HB_POS(perf, pos);   // queue position for the heartbeat (before the wait)
    unsigned bad = read_head(words, nwords, w0, wt);
    const unsigned op = w0 >> 28, nw = (w0 >> 26) & 3;
    if (!bad && op > 3) bad = 4;
    U32 b1 = 0, b2 = 0; const unsigned w = (w0 >> 20) & 31; const uint32_t n = (w0 & 0xFFFFF).to_uint();
    if (!bad && op != 0) {
      b1 = words.read(); b2 = words.read(); nwords += 2;
      if (op == 3) { if (w) bad = 4; else if (n == 0) bad = 8; }
      else { if (b2 >> 20) bad = 4; else if (w < 1 || w > 16 || n < 1) bad = 8; }
    }
    if (bad) { err.write((ErrRec(pos) << 32) | ErrRec(bad)); break; }
    if (wait_counters_p(cnt, latest, wt, nw, wa, rq, rs)) break;
    if (op == 0) break;
    ++ninstr;
    // ranges (checked once the waits hold, like the golden)
    const uint64_t units = op == 3 ? (uint64_t(n) * 4 + 63) / 64 : (uint64_t(n) * w * 4 + 63) / 64;
    if (uint64_t(b1.to_uint()) + units > fact_beats || (op != 3 && (b2 & 0x7FFFF).to_uint() + uint64_t(n) > group_addrs)) { err.write((ErrRec(pos) << 32) | ErrRec(8)); break; }
    MemCmd c = 0; c.range(1, 0) = op == 3 ? 2 : 1; c.range(6, 2) = w; c.range(26, 7) = n; c.range(58, 27) = b1;
    if (op == 3) c.range(110, 79) = b2; else c.range(78, 59) = b2 & 0xFFFFF;
    DBG("MEMQ op=%u n=%u hbm=%u\n", op, n, b1.to_uint());
    if (op == 1 || op == 3) to_load.write(c);
    if (op == 2 || op == 3) to_store.write(c);
  }
  const uint32_t after = md_finish(to_load, to_store, wa, rq, rs, perf, ninstr) >> 31;
  drain_words(words, nwords + after, beats); drain_counters(cnt, after);
}

// LOAD: HBM beats -> vectors of w floats -> pool; PIVCHK: read the unit segment, apply the zero-pivot rule, pass the beats to MemStore
// opt1 (MEM per-instruction overhead, approved 2026-12-06): a LOAD does not wait for its pool write acks before the next command; up to kLdQ LOADs are
// in flight; per group the pool writes issued and the acks received are counted, every LOAD keeps the write count of its group after its last write,
// and LD is sent in LOAD order once its group's acks reach that mark (one compare per cycle; a search for the owner of each ack was 10 ns). While the last beats of a LOAD arrive, the HBM reads of the next LOAD are already requested (the command is read ahead).
constexpr int kLdQ = 4;
// count the pool write acks of both groups
#define LDQ_ACKS() { bool ak_; if (wack0.try_read(ak_)) { ++ac0; --out0; } if (wack1.try_read(ak_)) { ++ac1; --out1; } }
#ifdef M0_MUTANT_LD_EARLY   // mutation: LD as soon as a LOAD's vectors are written, before its acks
#define LDQ_HEAD_DONE() (qn != 0 && qh != cur)
#else
#define LDQ_HEAD_DONE() (qn != 0 && qh != cur && int32_t((qg[qh] ? ac1 : ac0) - qe[qh]) >= 0)
#endif
#define LDQ_SEND() \
  if (LDQ_HEAD_DONE() && !ev_ld.full()) { AUD_EXPECT("LD", qg[qh] ? 1 : 0, 5, qm[qh]); ev_ld.write(true); qh = (qh + 1) % kLdQ; --qn; }
void MemLoad(tapa::istream<MemCmd>& cmd, tapa::async_mmap<Word>& fact, tapa::ostream<bool>& ev_ld, tapa::ostream<PoolWr>& wr0, tapa::ostream<PoolWr>& wr1,
             tapa::istream<bool>& wack0, tapa::istream<bool>& wack1, tapa::ostream<PivRaw>& piv_raw,
             tapa::ostream<bool>& done, tapa::ostream<Word>& perf) {   // (opt1: no timer client; its pair went to DiagFront)
  uint32_t n_loads = 0, n_vecs = 0, it_load = 0, st_data = 0, st_pool = 0, n_pivbeats = 0, it_piv = 0;   // performance counters: iterations of the pipelined loops are cycles
  uint32_t qe[kLdQ]; bool qg[kLdQ]; uint64_t qm[kLdQ];   // in-flight LOADs: group write count after the last write, group, audit mark
#pragma HLS array_partition variable = qe complete
#pragma HLS array_partition variable = qg complete
#pragma HLS array_partition variable = qm complete
  for (int k = 0; k < kLdQ; ++k) { qe[k] = 0; qg[k] = false; qm[k] = 0; }
  unsigned qh = 0, qn = 0, cur = kLdQ;   // head, count, slot of the LOAD being written (kLdQ: none)
  uint32_t wi0 = 0, wi1 = 0, ac0 = 0, ac1 = 0;   // pool writes issued / acks received per group (wrap-safe differences)
  ap_uint<9> out0 = 0, out1 = 0;                 // pool writes without ack per group (credits; a small counter keeps the write decision short)
  MemCmd nxt = 0; bool have_nxt = false; uint32_t pre = 0;   // command read ahead; HBM beats of it already requested
LOADQ:
  for (;;) {
    M0_JITTER();
    MemCmd c;
    if (have_nxt) { c = nxt; have_nxt = false; }
    else {
    LDCMD:   // acks and LDs go on while waiting: an LD may be what the producer of the next command waits for
      for (;;) { M0_JITTER(); LDQ_ACKS(); LDQ_SEND(); if (cmd.try_read(c)) break; }
    }
    const unsigned kind = c.range(1, 0);
    if (kind != 1 || qn == kLdQ) {   // END / PIVCHK: every LOAD finished first; a LOAD: a free slot
    LDDRAIN:
      while (kind != 1 ? qn != 0 : qn == kLdQ) { M0_JITTER(); LDQ_ACKS(); LDQ_SEND(); }
    }
    if (kind == 0) break;
    const unsigned w = c.range(6, 2); const uint32_t n = c.range(26, 7).to_uint(), hbm = c.range(58, 27).to_uint();
    if (kind == 2) {   // PIVCHK: n FP32 values, 16 per beat
      const uint32_t col0 = c.range(110, 79).to_uint(), beats = (n + 15) / 16;
      uint32_t issued = 0, got = 0;
    PIVR:
      while (got < beats) {
#pragma HLS pipeline II = 1
        M0_JITTER();
        ++it_piv;
        if (issued < beats && !fact.read_addr.full()) { fact.read_addr.write(hbm + issued); ++issued; }
        if (!piv_raw.full()) {
          Word b; if (fact.read_data.try_read(b)) {
            // the zero-pivot rule runs in PivCalc: read, 16 pivot rules and two stream writes in one loop were 5 ns
            const uint32_t left = n - got * 16;
            piv_raw.write((PivRaw(0) << 549) | (PivRaw(left >= 16 ? 16u : left) << 544) | (PivRaw(col0 + got * 16) << 512) | PivRaw(b)); ++got; ++n_pivbeats;
          }
        }
      }
      continue;
    }
    const bool g1 = c[78]; const uint32_t off = c.range(77, 59).to_uint();
    const uint32_t floats = n * w, beats = (floats + 15) / 16;
    Word lane_mask = 0;
    for (int k = 0; k < 16; ++k) {
#pragma HLS unroll
      lane_mask.range(32 * k + 31, 32 * k) = (unsigned(k) < w) ? 0xFFFFFFFFu : 0u;
    }
    cur = (qh + qn) % kLdQ; qg[cur] = g1; ++qn;
    ap_uint<1024> win = 0; uint32_t issued = pre, got = 0, vec = 0; pre = 0;
    ap_uint<6> have = 0; ap_uint<5> s0 = 0; ap_uint<6> s0w = w;
    uint32_t nb_beats = 0, nb_hbm = 0;   // the read-ahead LOAD's beats and HBM address
    ++n_loads; n_vecs += n;
  LOAD:
    while (vec < n) {
#pragma HLS pipeline II = 1
      M0_JITTER();
      ++it_load;
      if (issued < beats) { if (!fact.read_addr.full()) { fact.read_addr.write(hbm + issued); ++issued; } }
      else if (!have_nxt) {
        if (cmd.try_read(nxt)) { have_nxt = true; nb_hbm = nxt.range(58, 27).to_uint(); nb_beats = nxt.range(1, 0) == 1 ? (nxt.range(26, 7).to_uint() * unsigned(nxt.range(6, 2)) + 15) / 16 : 0u; }
      } else if (pre < nb_beats && !fact.read_addr.full()) { fact.read_addr.write(nb_hbm + pre); ++pre; }   // the next LOAD's beats, behind this one's
      bool wrote = false;
      const bool room = g1 ? (out1 < kCredits && !wr1.full()) : (out0 < kCredits && !wr0.full());
      if (have >= s0w && room) {
        const ap_uint<1024> cc = win >> (128 * (s0 >> 2));
        const Word v = Word(cc >> (32 * (s0 & 3))) & lane_mask;
        const PoolWr r = (PoolWr(v) << 20) | PoolWr(off + vec);
        AUD_ISSUE(g1 ? 1 : 0, 5); if (g1) { wr1.write(r); ++wi1; ++out1; } else { wr0.write(r); ++wi0; ++out0; }
        ++vec; wrote = true;
        if (s0w >= 16) { win >>= 512; have -= 16; s0 = s0w - 16; } else s0 = s0w;
        s0w = s0 + w;
      }
      bool got_now = false;
      if (!wrote && got < beats && have <= 16) {
        Word bt; if (fact.read_data.try_read(bt)) { if (have == 0) win.range(511, 0) = bt; else win.range(1023, 512) = bt; have += 16; ++got; got_now = true; }
      }
      if (!wrote) { if (have < s0w) { if (!got_now) ++st_data; } else ++st_pool; }   // no vector this cycle: waiting for HBM data / for a credit or room in the pool write FIFO
      LDQ_SEND();   // with last cycle's ack counts (short path to ev_ld)
      LDQ_ACKS();
    }
    qe[cur] = g1 ? wi1 : wi0;
#ifndef __SYNTHESIS__
    qm[cur] = g_m0_audit.iss[g1 ? 1 : 0][5];
#endif
    cur = kLdQ;
  }
  piv_raw.write(PivRaw(1) << 549);
  const uint32_t t_end = 0;   // no timer client (opt1)
  { uint32_t v[16] = {n_loads, n_vecs, it_load, st_data, st_pool, n_pivbeats, it_piv, t_end, 0, 0, 0, 0, 0, 0, 0, 0}; perf.write(perf_word(v)); }
  done.write(true);
}

// PIVCHK: the zero-pivot rule on the 16 lanes of a beat (16 parallel copies of the logic), the beat on to MemStore, the lane kinds on to PivRec. Blocking read after an
// empty() check, like ArrayExec: the read, the rule and the writes sit in different pipeline stages
void PivCalc(tapa::istream<PivRaw>& piv_raw, tapa::ostream<Word>& piv_data, tapa::ostream<PivKinds>& piv_kinds, uint32_t pivot_floor, uint32_t pivot_mode) {
  bool ending = false;
PIVC:
  for (;;) {
#pragma HLS pipeline II = 1
    M0_JITTER();
    if (ending) break;
    if (!piv_raw.empty()) {
      const PivRaw r = piv_raw.read();
      if (r[549]) { piv_kinds.write(PivKinds(1) << 64); ending = true; }
      else {
        const unsigned lanes = r.range(548, 544); const ap_uint<512> b = r.range(511, 0);
        Word o = 0; ap_uint<32> kinds = 0;
        for (int k = 0; k < 16; ++k) {
#pragma HLS unroll
          const bool valid = (unsigned)k < lanes;
          const ap_uint<32> raw = b.range(32 * k + 31, 32 * k); ap_uint<32> u = raw; unsigned kd;
          PIVOT_RULE_BITS(u, kd, pivot_floor, pivot_mode != 0);
          o.range(32 * k + 31, 32 * k) = valid ? u : raw; kinds.range(2 * k + 1, 2 * k) = valid ? kd : 0u;   // unconditional range assignments (see docs/TOOLCHAIN_NOTES.md 14)
        }
        piv_data.write(o); piv_kinds.write((PivKinds(r.range(543, 512)) << 32) | PivKinds(kinds));
      }
    }
  }
}

// PIVCHK zero-pivot records: {kind[63:32], column[31:0]} per non-trivial lane, in lane order; kind 0 (end) for the Log
void PivRec(tapa::istream<PivKinds>& piv_kinds, tapa::ostream<Rec>& rec) {
  // one pipelined loop: a beat without records takes one cycle, a beat with records one cycle per record (the lowest remaining lane next). A loop over
  // the 16 lanes per beat made every PIVCHK beat cost ~17 cycles and throttled MemLoad -> PivCalc -> MemStore (cosim 2026-12-05: poli4 ended in a
  // 21,000-cycle PIVCHK tail)
  ap_uint<32> rem = 0; uint32_t col = 0;
PREC:
  for (;;) {
#pragma HLS pipeline II = 1
    if (rem == 0) {
      const PivKinds m = piv_kinds.read();
      if (m[64]) break;
      rem = m.range(31, 0); col = m.range(63, 32).to_uint();
    } else {
      unsigned lo = 0;
      for (int k = 15; k >= 0; --k) {
#pragma HLS unroll
        if (rem.range(2 * k + 1, 2 * k) != 0) lo = k;
      }
      rec.write((Rec(rem.range(2 * lo + 1, 2 * lo).to_uint()) << 32) | Rec(col + lo));
      rem.range(2 * lo + 1, 2 * lo) = 0;
    }
  }
  rec.write(0);
}

// STORE: pool -> vectors -> 64-byte beats -> HBM; SR when the vectors are read out, ST when the write responses are back. PIVCHK: write the beats back.
// opt1 (MEM per-instruction overhead, approved 2026-12-06): a STORE does not wait for its HBM write responses before the next command; the responses go to
// a queue of in-flight STOREs and PIVCHKs in MEMQ order: the HBM beats written and the beats answered are counted, every entry keeps the written count
// after its last beat (a burst response may cover the end of one and the start of the next), ST in STORE order once the answered count reaches it
constexpr int kStQ = 4;
#define STQ_RESP() { uint8_t r_; if (fact.write_resp.try_read(r_)) { br += unsigned(r_) + 1; for (unsigned q_ = 0; q_ <= unsigned(r_); ++q_) AUD_DONE(3, 0); } }
#ifdef M0_MUTANT_ST_EARLY   // mutation: ST as soon as a STORE's beats are written, before their responses
#define STQ_HEAD_DONE() (sn != 0 && sh != cur && (int32_t(br - se[sh]) >= 0 || !sp[sh]))
#else
#define STQ_HEAD_DONE() (sn != 0 && sh != cur && int32_t(br - se[sh]) >= 0)
#endif
#define STQ_SEND() \
  if (STQ_HEAD_DONE() && (sp[sh] || !ev_st.full())) { if (!sp[sh]) { AUD_EXPECT("ST", 3, 0, sm[sh]); ev_st.write(true); } sh = (sh + 1) % kStQ; --sn; }
void MemStore(tapa::istream<MemCmd>& cmd, tapa::async_mmap<Word>& fact, tapa::ostream<bool>& ev_st, tapa::ostream<bool>& ev_sr,
              tapa::ostream<ap_uint<20>>& rd0, tapa::ostream<ap_uint<20>>& rd1, tapa::istream<Word>& rresp0, tapa::istream<Word>& rresp1,
              tapa::istream<Word>& piv_data, tapa::ostream<bool>& done, tapa::ostream<bool>& rq, tapa::istream<uint32_t>& rs, tapa::ostream<Word>& perf) {
  uint32_t n_stores = 0, n_vecs = 0, it_store = 0, it_piv = 0, n_pivbeats = 0;   // performance counters
  uint32_t npiv = 0;
  uint32_t se[kStQ]; bool sp[kStQ]; uint64_t sm[kStQ];   // in-flight STOREs / PIVCHKs: beats written after its last one, PIVCHK, audit mark
#pragma HLS array_partition variable = se complete
#pragma HLS array_partition variable = sp complete
#pragma HLS array_partition variable = sm complete
  for (int k = 0; k < kStQ; ++k) { se[k] = 0; sp[k] = false; sm[k] = 0; }
  uint32_t bw = 0, br = 0;   // HBM beats written / answered (wrap-safe differences)
  unsigned sh = 0, sn = 0, cur = kStQ;   // head, count, slot being written (kStQ: none)
STOREQ:
  for (;;) {
    M0_JITTER();
    MemCmd c;
  STCMD:   // responses and STs go on while waiting: an ST may be what the producer of the next command waits for
    for (;;) { M0_JITTER(); STQ_RESP(); STQ_SEND(); if (cmd.try_read(c)) break; }
    const unsigned kind = c.range(1, 0);
    if (kind == 0 || sn == kStQ) {   // END: every response back (MEMQ END waits for the PIVCHK writes too); otherwise a free slot
    STDRAIN:
      while (kind == 0 ? sn != 0 : sn == kStQ) { M0_JITTER(); STQ_RESP(); STQ_SEND(); }
    }
    if (kind == 0) break;
    const unsigned w = c.range(6, 2); const uint32_t n = c.range(26, 7).to_uint(), hbm = c.range(58, 27).to_uint();
    if (kind == 2) {
      const uint32_t beats = (n + 15) / 16; uint32_t sent = 0;
      cur = (sh + sn) % kStQ; sp[cur] = true; ++sn;
    PIVW:
      while (sent < beats) {
#pragma HLS pipeline II = 1
        M0_JITTER();
        ++it_piv;
        if (!fact.write_addr.full() && !fact.write_data.full()) { Word b; if (piv_data.try_read(b)) { ++n_pivbeats; AUD_ISSUE(3, 0); fact.write_addr.write(hbm + sent); fact.write_data.write(b); ++sent; ++bw; } }
        STQ_RESP();
      }
      se[cur] = bw; cur = kStQ; ++npiv;
      continue;
    }
    const bool g1 = c[78]; const uint32_t off = c.range(77, 59).to_uint();
    const uint32_t floats = n * w, beats = (floats + 15) / 16;
    Word lane_mask = 0;
    for (int k = 0; k < 16; ++k) {
#pragma HLS unroll
      lane_mask.range(32 * k + 31, 32 * k) = (unsigned(k) < w) ? 0xFFFFFFFFu : 0u;
    }
    cur = (sh + sn) % kStQ; sp[cur] = false; ++sn;
    ap_uint<1024> win = 0; uint32_t req = 0, recv = 0, sent = 0; bool sr_sent = false;
    ap_uint<6> fill = 0; ap_uint<9> inflight = 0; Word out = 0;
    bool pend = false; ap_uint<20> raddr = off;
    ap_uint<1024> s2cc = 0; bool s2v = false, s2e = false;   // link7 timing: the vector shifted into window position last cycle, and whether it completes a beat
    ++n_stores; n_vecs += n;
  STORE:
    while (sent < beats || pend || !sr_sent) {   // until the last beat is written and SR sent; the responses are collected later
#pragma HLS pipeline II = 1
      M0_JITTER();
      ++it_store;
      bool asked = false, answered = false;
      if (req < n && inflight < kCredits) { if (g1 ? rd1.try_write(raddr) : rd0.try_write(raddr)) { AUD_ISSUE(g1 ? 1 : 0, 6); ++req; ++raddr; asked = true; } }
      const bool can_out = !fact.write_addr.full() && !fact.write_data.full();
      const bool free_slot = !pend || can_out;
      if (pend && can_out) { AUD_ISSUE(3, 0); fact.write_addr.write(hbm + sent); fact.write_data.write(out); ++sent; ++bw; pend = false; }
      // packing in two stages (link6 missed 250 MHz on the one-cycle version: the beat-complete select fanned out to 1,536 bits, -0.58 ns):
      // stage 2 merges last cycle's shifted vector into the window (OR and a select from registers); stage 1 shifts a new vector into window position,
      // with the shift and the beat-complete flag from the small fill counter
      (void)free_slot;
      if (s2v && !pend) {
        const ap_uint<1024> nwv = win | s2cc;
        if (s2e) { out = nwv.range(511, 0); pend = true; win = nwv >> 512; } else win = nwv;
        s2v = false;
      }
      if (!s2v) {
        if (recv < n) {
          Word v; if (g1 ? rresp1.try_read(v) : rresp0.try_read(v)) {
            s2cc = (ap_uint<1024>(v & lane_mask) << (32 * (fill & 3))) << (128 * (fill >> 2));
            const ap_uint<6> nf = fill + w; s2e = nf >= 16; fill = s2e ? ap_uint<6>(nf - 16) : nf; s2v = true; ++recv; answered = true;
          }
        } else if (fill > 0 && !pend) { out = win.range(511, 0); pend = true; fill = 0; win = 0; }
      }
#ifdef M0_MUTANT_SR_EARLY   // mutation: SR counts when the last read request is issued
      if (!sr_sent && req == n && !ev_sr.full()) { AUD_ALL("SR", g1 ? 1 : 0, 6); ev_sr.write(true); sr_sent = true; }
#else
      if (!sr_sent && recv == n && !ev_sr.full()) { AUD_ALL("SR", g1 ? 1 : 0, 6); ev_sr.write(true); sr_sent = true; }   // read-out complete: the pool range may be reused
#endif
      STQ_SEND();   // with last cycle's response count (short path to ev_st)
      STQ_RESP();
      if (asked && !answered) ++inflight; else if (!asked && answered) --inflight;
    }
    se[cur] = bw;
#ifndef __SYNTHESIS__
    sm[cur] = g_m0_audit.iss[3][0];
#endif
    cur = kStQ;
  }
  // end marker to both pool groups (bit 19 of a MEM read; reads address 0, the answer is dropped): each sends its counters to Log once and restarts them
  // the answers are collected in a loop of their own: in one block HLS put the marker writes and the answer reads in the same state (deadlock, cosim o9)
  rd0.write(ap_uint<20>(1) << 19); rd1.write(ap_uint<20>(1) << 19);
  bool mk0 = false, mk1 = false;
MARKR:
  while (!(mk0 && mk1)) { Word v_; if (!mk0 && rresp0.try_read(v_)) mk0 = true; if (!mk1 && rresp1.try_read(v_)) mk1 = true; }
  const uint32_t t_end = tm_now(rq, rs);
  { uint32_t v[16] = {n_stores, n_vecs, it_store, n_pivbeats, it_piv, t_end, npiv, 0, 0, 0, 0, 0, 0, 0, 0, 0}; perf.write(perf_word(v)); }
  done.write(true);
}

// ---------------- pool group: URAM, two ports per cycle; clients in priority order: array write, array target read, array source read (stream / resident),
// diagonal write, diagonal read, MEM write, MEM read ----------------
// Split for the floorplan (docs/DECISIONS.md 2026-12-02): TAPA's U280 slots hold at most 192 URAM, a group needs 288. A group = the arbiter task PoolGroup<g>
// (store 0: addresses 0 .. 49151, 96 URAM) + two store tasks PoolStore<g>_1 / _2 (49152 .. 98303, 98304 .. 147455, 96 URAM each). The arbiter grants two
// requests per cycle as before and sends them to the stores (one request word per store per cycle: both ports) and a tag (with the store-0 results) to
// PoolRetire<g>, which hands the results to the clients in issue order: every client sees its responses in order, the stores need no ordering between them.
constexpr unsigned kStoreAddrs = 49152;
typedef ap_uint<2 * (1 + 1 + 16 + 512)> StoreReq;   // per port: valid, write, offset, data (port a in the low half)
typedef ap_uint<1024> StoreResp;                       // qa (low), qb
#define STORE_ACCESS(LO, HI, V, W, OFF, D, Q) \
    if (V) { const bool h_ = (OFF) >= 32768; const ap_uint<15> o_ = (OFF).range(14, 0); \
      if (W) { if (h_) HI[o_.range(13, 0)] = (D); else LO[o_] = (D); } else (Q) = h_ ? HI[o_.range(13, 0)] : LO[o_]; }
#define POOL_STORE(NAME) \
void NAME(tapa::istream<StoreReq>& req, tapa::ostream<StoreResp>& resp) { \
  static Word lo[kBankAddrs], hi[kBank4Addrs]; \
  _Pragma("HLS bind_storage variable = lo type = ram_t2p impl = uram latency = 3") \
  _Pragma("HLS bind_storage variable = hi type = ram_t2p impl = uram latency = 3") \
  for (;;) { \
    _Pragma("HLS pipeline II = 1") \
    _Pragma("HLS dependence variable = lo inter false") \
    _Pragma("HLS dependence variable = hi inter false") \
    M0_JITTER(); \
    StoreReq r; \
    if (req.try_read(r)) { \
      const bool va = r[0], wa = r[1], vb = r[530], wb = r[531]; const ap_uint<16> oa = r.range(17, 2), ob = r.range(547, 532); \
      const Word da = r.range(529, 18), db = r.range(1059, 548); Word qa = 0, qb = 0; \
      STORE_ACCESS(lo, hi, va, wa, oa, da, qa) STORE_ACCESS(lo, hi, vb, wb, ob, db, qb) \
      resp.write((StoreResp(qb) << 512) | StoreResp(qa)); \
    } \
  } \
}
POOL_STORE(PoolStore0_1)
POOL_STORE(PoolStore0_2)
POOL_STORE(PoolStore1_1)
POOL_STORE(PoolStore1_2)
// tag of a granted pair (arbiter -> retire): ga [6:0], gb [13:7], store of a [15:14], of b [17:16], flag [18], store-0 results qa [530:19], qb [1042:531]
typedef ap_uint<19 + 1024> PoolTag;
#define POOL_GROUP(NAME, GID) \
void NAME(tapa::istream<PoolWr>& tgt_wr, tapa::istream<ap_uint<20>>& tgt_rd, tapa::istream<ap_uint<21>>& src_rd, tapa::istream<PoolWr>& dia_wr, \
          tapa::istream<ap_uint<20>>& dia_rd, tapa::istream<PoolWr>& mem_wr, tapa::istream<ap_uint<20>>& mem_rd, \
          tapa::ostream<StoreReq>& req1, tapa::ostream<StoreReq>& req2, tapa::ostream<PoolTag>& tag, tapa::ostream<Word>& pperf) { \
  static Word lo[kBankAddrs], hi[kBank4Addrs]; \
  _Pragma("HLS bind_storage variable = lo type = ram_t2p impl = uram latency = 3") \
  _Pragma("HLS bind_storage variable = hi type = ram_t2p impl = uram latency = 3") \
  /* counters (opt1 measurement), per invocation: cycles from the first request to MemStore's end marker, cycles with a grant, with two grants, with a request left waiting, waiting requests x cycles, grants per client */ \
  bool pc_on = false; uint32_t pc_cyc = 0, pc_busy = 0, pc_two = 0, pc_wait = 0, pc_wsum = 0, pc_g[8] = {0, 0, 0, 0, 0, 0, 0, 0}; \
  for (;;) { \
    _Pragma("HLS pipeline II = 1") \
    _Pragma("HLS dependence variable = lo inter false") \
    _Pragma("HLS dependence variable = hi inter false") \
    M0_JITTER(); \
    ap_uint<7> el = 0; \
    el[0] = !tgt_wr.empty(); el[1] = !tgt_rd.empty(); el[2] = !src_rd.empty(); el[3] = !dia_wr.empty(); el[4] = !dia_rd.empty(); el[5] = !mem_wr.empty(); el[6] = !mem_rd.empty(); \
    const ap_uint<7> ga = el & (ap_uint<7>(~el) + 1), rest = el & ~ga, gb = rest & (ap_uint<7>(~rest) + 1), hit = ga | gb; \
    const bool ta = ga != 0, tb = gb != 0; \
    { const unsigned nreq = el[0] + el[1] + el[2] + el[3] + el[4] + el[5] + el[6], ng = (ta ? 1u : 0u) + (tb ? 1u : 0u); \
      pc_on = pc_on || nreq != 0; pc_cyc += pc_on; pc_busy += ng != 0; pc_two += ng == 2; pc_wait += nreq > ng; pc_wsum += nreq - ng; } \
    ap_uint<19> addr[7]; Word data[7]; bool flag = false; \
    for (int c = 0; c < 7; ++c) { _Pragma("HLS unroll") addr[c] = 0; data[c] = 0; } \
    if (hit[0]) { const PoolWr w = tgt_wr.read(); addr[0] = w.range(18, 0); data[0] = w >> 20; } \
    if (hit[1]) { addr[1] = tgt_rd.read().range(18, 0); } \
    if (hit[2]) { const ap_uint<21> x = src_rd.read(); addr[2] = x.range(18, 0); flag = x[20]; } \
    if (hit[3]) { const PoolWr w = dia_wr.read(); addr[3] = w.range(18, 0); data[3] = w >> 20; } \
    if (hit[4]) { addr[4] = dia_rd.read().range(18, 0); } \
    if (hit[5]) { const PoolWr w = mem_wr.read(); addr[5] = w.range(18, 0); data[5] = w >> 20; } \
    bool fin = false; if (hit[6]) { const ap_uint<20> x = mem_rd.read(); addr[6] = x.range(18, 0); fin = x[19]; } \
    pc_g[0] += hit[0]; pc_g[1] += hit[1]; pc_g[2] += hit[2] && !flag; pc_g[3] += hit[2] && flag; pc_g[4] += hit[3]; pc_g[5] += hit[4]; pc_g[6] += hit[5]; pc_g[7] += hit[6] && !fin; \
    if (fin) { uint32_t v_[16] = {pc_cyc, pc_busy, pc_two, pc_wait, pc_wsum, pc_g[0], pc_g[1], pc_g[2], pc_g[3], pc_g[4], pc_g[5], pc_g[6], pc_g[7], 0, 0, 0x504F4F4Cu}; \
      Word w_ = 0; for (int q_ = 0; q_ < 16; ++q_) { _Pragma("HLS unroll") w_.range(32 * q_ + 31, 32 * q_) = v_[q_]; } pperf.write(w_); \
      pc_on = false; pc_cyc = 0; pc_busy = 0; pc_two = 0; pc_wait = 0; pc_wsum = 0; for (int q_ = 0; q_ < 8; ++q_) { _Pragma("HLS unroll") pc_g[q_] = 0; } }   /* once per invocation, at MemStore's end marker */ \
    const ap_uint<7> wmask = 0x29;   /* clients 0, 3, 5 write */ \
    const bool wa = (ga & wmask) != 0, wb = (gb & wmask) != 0; \
    ap_uint<19> aa = 0, ab = 0; Word da = 0, db = 0; \
    /* opt1 (CP latency): store index and offset per client, in parallel with the grant, then selected like the address (was: select, then compare and subtract) */ \
    ap_uint<2> sc[7]; ap_uint<16> oc[7]; \
    for (int c = 0; c < 7; ++c) { _Pragma("HLS unroll") sc[c] = addr[c] >= 2 * kStoreAddrs ? 2u : addr[c] >= kStoreAddrs ? 1u : 0u; \
      oc[c] = addr[c] - (addr[c] >= 2 * kStoreAddrs ? 2 * kStoreAddrs : addr[c] >= kStoreAddrs ? kStoreAddrs : 0u); } \
    ap_uint<2> sa2 = 0, sb2 = 0; ap_uint<16> oa = 0, ob = 0; \
    for (int c = 0; c < 7; ++c) { _Pragma("HLS unroll") if (ga[c]) { aa |= addr[c]; da |= data[c]; sa2 |= sc[c]; oa |= oc[c]; } if (gb[c]) { ab |= addr[c]; db |= data[c]; sb2 |= sc[c]; ob |= oc[c]; } } \
    const unsigned sa = sa2, sb = sb2; \
    /* the requests to stores 1 and 2 first (they lead to the longest path back), then the access to store 0 here */ \
    const bool p1a = ta && sa == 1, p1b = tb && sb == 1, p2a = ta && sa == 2, p2b = tb && sb == 2; \
    StoreReq r1 = 0, r2 = 0; \
    r1[0] = p1a; r1[1] = wa; r1.range(17, 2) = oa; r1.range(529, 18) = da; r1[530] = p1b; r1[531] = wb; r1.range(547, 532) = ob; r1.range(1059, 548) = db; \
    r2 = r1; r2[0] = p2a; r2[530] = p2b; \
    if (ta) PSEQ_ISSUE(GID, p1a || p1b, p2a || p2b); \
    if (p1a || p1b) req1.write(r1); \
    if (p2a || p2b) req2.write(r2); \
    Word qa = 0, qb = 0; \
    STORE_ACCESS(lo, hi, ta && sa == 0, wa, oa, da, qa) STORE_ACCESS(lo, hi, tb && sb == 0, wb, ob, db, qb) \
    if (ta) { \
      PoolTag t = 0; t.range(6, 0) = ga; t.range(13, 7) = gb; t.range(15, 14) = sa; t.range(17, 16) = tb ? sb : 0u; t[18] = flag; \
      t.range(530, 19) = qa; t.range(1042, 531) = qb; tag.write(t); \
    } \
  } \
}
POOL_GROUP(PoolGroup0, 0)
POOL_GROUP(PoolGroup1, 1)
// retire in issue order: the tag says which stores answer this pair (a store's answers come in its request order); the results go to the clients
#define POOL_RETIRE(NAME, GID) \
void NAME(tapa::istream<PoolTag>& tag, tapa::istream<StoreResp>& resp1, tapa::istream<StoreResp>& resp2, \
          tapa::ostream<bool>& tgt_ack, tapa::ostream<Word>& tgt_resp, tapa::ostream<Word>& src_resp, tapa::ostream<Word>& res_resp, tapa::ostream<bool>& dia_ack, \
          tapa::ostream<Word>& dia_resp, tapa::ostream<bool>& mem_ack, tapa::ostream<Word>& mem_resp) { \
  /* link8: the answers of stores 1 and 2 are taken ahead into one register each (h1, h2; a register is not read again before its answer is used) and the */ \
  /* pair is retired when its tag and the answers it needs are all there. The former test of resp1 / resp2 `empty()` left iterations without any effect, */ \
  /* which HLS made an inner wait loop: the main loop was not pipelined (6 states, 1 tag per 4 cycles; link6 waveforms, pesa). */ \
  bool have = false, h1 = false, h2 = false; PoolTag hd = 0; StoreResp r1 = 0, r2 = 0; PSEQ_DECL \
  for (;;) { \
    _Pragma("HLS pipeline II = 1") \
    M0_JITTER(); \
    if (!have) have = tag.try_read(hd); \
    if (!h1) { if (resp1.try_read(r1)) { PSEQ_GOT(GID, 1, h1, pid1_); h1 = true; } } \
    if (!h2) { if (resp2.try_read(r2)) { PSEQ_GOT(GID, 2, h2, pid2_); h2 = true; } } \
    const ap_uint<7> hga = hd.range(6, 0), hgb = hd.range(13, 7); const unsigned hsa = hd.range(15, 14), hsb = hd.range(17, 16); \
    const bool n1 = (hga != 0 && hsa == 1) || (hgb != 0 && hsb == 1), n2 = (hga != 0 && hsa == 2) || (hgb != 0 && hsb == 2); \
    if (have && (!n1 || h1) && (!n2 || h2)) { \
      PSEQ_USE(GID, n1, n2); \
      const Word qa = hsa == 1 ? Word(r1.range(511, 0)) : hsa == 2 ? Word(r2.range(511, 0)) : Word(hd.range(530, 19)); \
      const Word qb = hsb == 1 ? Word(r1.range(1023, 512)) : hsb == 2 ? Word(r2.range(1023, 512)) : Word(hd.range(1042, 531)); \
      const ap_uint<7> hit = hga | hgb; const bool flag = hd[18]; \
      Word q[7]; \
      for (int c = 0; c < 7; ++c) { _Pragma("HLS unroll") q[c] = hga[c] ? qa : qb; } \
      AUD_DONE_HITS(GID, hit); \
      if (hit[0]) { CREDIT_CHECK(tgt_ack, GID); tgt_ack.write(true); } \
      if (hit[1]) tgt_resp.write(q[1]); \
      if (hit[2] && flag) res_resp.write(q[2]); \
      if (hit[2] && !flag) src_resp.write(q[2]); \
      if (hit[3]) dia_ack.write(true); \
      if (hit[4]) dia_resp.write(q[4]); \
      if (hit[5]) mem_ack.write(true); \
      if (hit[6]) mem_resp.write(q[6]); \
      if (n1) h1 = false; \
      if (n2) h2 = false; \
      have = false; \
    } \
  } \
}
POOL_RETIRE(PoolRetire0, 0)
POOL_RETIRE(PoolRetire1, 1)


// ---------------- CompEngine: COMPQ decode and waits -> arm commands; no drain between instructions ----------------
// ArmCmd: [19:0] resident start (pool addr with group bit, or source-buffer slot) | [35:20] mask | [40:36] w_s | [60:41] inflow start | [80:61] inflow length |
//         [100:81] target base (pool) | [105:101] w_o | [107:106] source (0 pool, 1 source buffer) | [109:108] kind (0 APPLY arm, 1 TRSM arm, 2 instruction end, 3 queue end)
//         | [110] TRSM: write the source buffer too | [122:111] TRSM: source-buffer slot of the first inflow vector
static uint32_t ce_finish(tapa::ostream<ArmCmd>& arm, WaitAcc& wa, tapa::ostream<bool>& rq, tapa::istream<uint32_t>& rs, tapa::ostream<Word>& perf, uint32_t n_trsm, uint32_t n_group, uint32_t n_targets) {
  ArmCmd q = 0; q.range(109, 108) = 3; arm.write(q);
  wacc_resolve(wa, rs); const uint32_t t_end = tm_now(rq, rs);
  uint32_t v[16] = {wa.cyc[0], wa.cyc[1], wa.cyc[2], wa.cyc[3], wa.cyc[4], wa.nblocked, t_end, n_trsm, n_group, n_targets, 0, 0, 0, 0, 0, 0}; perf.write(perf_word(v));
  return t_end;
}
void CompEngine(tapa::istream<U32>& words, tapa::istream<Cnt>& cnt, tapa::ostream<ArmCmd>& arm, tapa::ostream<ap_uint<20>>& pos, tapa::ostream<ErrRec>& err,
                tapa::ostream<bool>& rq, tapa::istream<uint32_t>& rs, tapa::ostream<Word>& perf, uint32_t beats, uint32_t group_addrs) {
  Cnt latest = 0; uint32_t nwords = 0; WaitAcc wa; wacc_init(wa); uint32_t n_trsm = 0, n_group = 0, n_targets = 0;
COMPQ:
  for (;;) {
    M0_JITTER();
    poll(cnt, latest); if (latest[161]) break;
    const uint32_t pos0 = nwords; U32 w0, wt[2] = {0, 0}; HB_POS(perf, pos0);   // queue position for the heartbeat (before the wait)
    unsigned bad = read_head(words, nwords, w0, wt);
    const unsigned op = w0 >> 28, nw = (w0 >> 26) & 3;
    if (!bad && op != 0 && op != 2 && op != 3) bad = 4;   // 0x1 (v0 FACTOR) is illegal in v0.1
    if (bad) { err.write((ErrRec(pos0) << 32) | ErrRec(bad)); break; }
    if (op == 0) { wait_counters_p(cnt, latest, wt, nw, wa, rq, rs); break; }
    const unsigned w = (w0 >> 20) & 31; const ap_uint<20> pa = w0 & 0xFFFFF;
    if (op == 3) {   // TRSM: column panel (resident U^-1 rows from the ring, inflow the |R| L rows), then row panel (L^-1 rows, the |C| U columns); in place
      const uint32_t R = words.read().to_uint(), C = words.read().to_uint(); const U32 sb = words.read(); nwords += 3;
      if (sb >> 13) bad = 4; else if (w < 1 || w > 16 || R > 0xFFFFF || C > 0xFFFFF || (sb[12] && R + C > kSrcBufAddrs)) bad = 8;
      if (bad) { err.write((ErrRec(pos0) << 32) | ErrRec(bad)); break; }
      if (wait_counters_p(cnt, latest, wt, nw, wa, rq, rs)) break;
      ++n_trsm;
      if ((pa & 0x7FFFF).to_uint() + uint64_t(w) + R + C > group_addrs) { err.write((ErrRec(pos0) << 32) | ErrRec(8)); break; }
      DBG("COMP TRSM w=%u pool=%x R=%u C=%u sb=%x\n", w, pa.to_uint(), R, C, sb.to_uint());
      for (int ai = 0; ai < 2; ++ai) {
        ArmCmd c = 0; c.range(109, 108) = 1; c.range(40, 36) = w; c.range(105, 101) = w;
        c.range(60, 41) = ai ? ap_uint<20>(pa + w + R) : ap_uint<20>(pa + w); c.range(80, 61) = ai ? C : R;
        c[110] = sb[12]; c.range(122, 111) = ai ? ap_uint<12>(sb.range(11, 0) + R) : ap_uint<12>(sb.range(11, 0));
        arm.write(c);
      }
      ArmCmd e = 0; e.range(109, 108) = 2; arm.write(e);
      continue;
    }
    // APPLY_GROUP
    const U32 ncol = words.read(), nrow = words.read(), ntg = words.read(), hbm_s = words.read(), sb = words.read(); (void)hbm_s; nwords += 5;
    if (((ncol | nrow) >> 20) != 0 || (sb >> 13) != 0) bad = 4;
    else if (w < 1 || w > 16 || ntg == 0 || ncol < w || (sb[12] && ncol - w + nrow > kSrcBufAddrs)) bad = 8;
    if (bad) { err.write((ErrRec(pos0) << 32) | ErrRec(bad)); break; }
    if (wait_counters_p(cnt, latest, wt, nw, wa, rq, rs)) break;
    ++n_group;
    if ((pa & 0x7FFFF).to_uint() + uint64_t(ncol.to_uint()) + nrow.to_uint() > group_addrs) { err.write((ErrRec(pos0) << 32) | ErrRec(8)); break; }
    const uint32_t Rs = ncol.to_uint() - w; const bool use_buf = sb[12];
    // source vector i (>= w): pool address pa + i, or source-buffer slot (sb_off + i - w) mod 4096
    const ap_uint<20> base_src = use_buf ? ap_uint<20>(ap_uint<12>(sb.range(11, 0)) - w) : pa;
    bool aborted = false;
  // the target records as one pipelined word loop (opt1: the per-target loop with its arm and descriptor loops took 33+ cycles per target, the largest
  // fixed cost in the cycle model). One iteration reads one word (7 header words, then the V and the H descriptor words) or writes one more target
  // position of a run / of a two-position word; the arm commands go out with the last header word (V first, then H; ArrayReq consumes them in order).
    U32 t0 = 0, t1 = 0, t2 = 0, t3 = 0, t4 = 0, vn = 0;
    uint32_t t = 0, ph = 0, k = 0, nh = 0, run = 0, rst = 0, emitted = 0, tlen = 0, hlen_k = 0, tpos = 0, second = 0; bool pend2 = false, pendh = false; ArmCmd hcmd = 0;
    uint32_t hst_r = 0, hlen_r = 0, vlen_r = 0;   // computed as the header words arrive (one step per word: the cycle stays short)
  TDEC:
    while (t < ntg.to_uint() || run != 0 || pend2 || pendh) {
#pragma HLS pipeline II = 1
      M0_JITTER();
      if (pendh) { arm.write(hcmd); pendh = false; }                 // the H arm command, one iteration after the V one (one arm write per iteration)
      else if (run != 0) { pos.write(rst); ++rst; --run; }                 // the rest of a run (type 0)
      else if (pend2) { pos.write(second); pend2 = false; }          // the second position of a type-1 word
      else if (ph < 7) {
        const U32 d = words.read(); ++nwords; if (ph == 0) tpos = nwords - 1;
        const uint32_t hst_p = hst_r, hlen_p = hlen_r, vlen_p = vlen_r; const U32 t0_p = t0, t1_p = t1, t2_p = t2, t3_p = t3, t4_p = t4, vn_p = vn;   // header words as of the last iteration   // last iteration's values (no chain through the phases)
        if (ph == 0) t0 = d; if (ph == 1) t1 = d; if (ph == 2) t2 = d; if (ph == 3) { t3 = d; hst_r = d.to_uint() + popc16(ap_uint<16>(t2_p & 0xFFFF)); }   // popcount from the register, in parallel with the read
        if (ph == 4) { t4 = d; vlen_r = Rs - d.to_uint(); hlen_r = nrow.to_uint() - hst_p; } if (ph == 5) vn = d;
        if (ph == 6) {   // hn: check the header, send the arm commands
          const U32 hn = d;
          if ((t0_p >> 28) != 0 || (t1_p >> 20) != 0 || (t3_p >> 20) != 0 || (t4_p >> 20) != 0 || (vn_p >> 20) != 0 || (hn >> 20) != 0) bad = 4;
          else if (((t0_p >> 20) & 31) < 1 || ((t0_p >> 20) & 31) > 16) bad = 8;
          if (bad) { err.write((ErrRec(tpos) << 32) | ErrRec(bad)); aborted = true; break; }   // nothing of this target was issued yet
          ++n_targets;
          const ap_uint<20> o_col = t0_p & 0xFFFFF, o_row = t1_p & 0xFFFFF; const unsigned wo = (t0_p >> 20) & 31;
          const ap_uint<16> vmask = t2_p & 0xFFFF, hmask = t2_p >> 16; const uint32_t vres0 = t3_p.to_uint(), vstream = t4_p.to_uint();
          const uint32_t vlen = vlen_p, hst = hst_p, hlen = hlen_p;
          if (vn_p != 0) { ArmCmd c = 0; c.range(19, 0) = ap_uint<20>(base_src + ncol + vres0); c.range(35, 20) = vmask; c.range(40, 36) = w; c.range(60, 41) = ap_uint<20>(base_src + w + vstream);
            c.range(80, 61) = vlen; c.range(100, 81) = o_col; c.range(105, 101) = wo; c[106] = use_buf; arm.write(c); }
          if (hn != 0) { ArmCmd c = 0; c.range(19, 0) = ap_uint<20>(base_src + w + vstream); c.range(35, 20) = hmask; c.range(40, 36) = w; c.range(60, 41) = ap_uint<20>(base_src + ncol + hst);
            c.range(80, 61) = hlen; c.range(100, 81) = o_row; c.range(105, 101) = wo; c[106] = use_buf; hcmd = c; pendh = true; }
          nh = hn.to_uint(); hlen_k = hlen; k = 0; emitted = 0;
          if (vn_p != 0) { ph = 7; tlen = vlen; } else if (hn != 0) { ph = 8; tlen = hlen; } else { ph = 0; ++t; }
        } else ++ph;
      } else {   // a descriptor word of the V (ph 7) or the H (ph 8) arm
        const U32 d = words.read(); ++nwords;
        const bool type1 = ph == 7 ? t0[25] == 1 : t0[26] == 1;
        if (!type1) { const uint32_t st = (d & 0xFFFFF).to_uint(), ln = (d >> 20).to_uint(); if (ln != 0) { pos.write(st); ++emitted; run = ln - 1; rst = st + 1; emitted += ln - 1; } }
        else { pos.write(d & 0xFFFF); ++emitted; if (emitted < tlen) { pend2 = true; second = (d >> 16).to_uint(); ++emitted; } }
        ++k;
        if (k == (ph == 7 ? vn.to_uint() : nh)) {
          if (ph == 7 && nh != 0) { ph = 8; k = 0; emitted = 0; tlen = hlen_k; } else { ph = 0; ++t; }
        }
      }
    }
    ArmCmd e = 0; e.range(109, 108) = 2; arm.write(e);
    if (aborted) break;
  }
  const uint32_t after = ce_finish(arm, wa, rq, rs, perf, n_trsm, n_group, n_targets) >> 31;
  drain_words(words, nwords + after, beats); drain_counters(cnt, after);
}

// ---------------- Array: address side ----------------
// Meta: [19:0] target pool addr | [24:20] lanes w_o | [26] first resident of an arm (clears M) | [42:27] mask | [44:43] data source (0 pool g0, 1 pool g1,
//       2 source buffer, 3 ring) | [45] resident beat | [47:46] kind (0 beat, 1 instruction end, 2 queue end) | [51:48] row of M | [52] write mode (TRSM)
//       | [53] write the source buffer too | [63:54] unused; the source-buffer slot of a TRSM beat goes with the pool write (SrcBuf write command)
void ArrayReq(tapa::istream<ArmCmd>& arm, tapa::istream<ap_uint<20>>& pos, tapa::ostream<ap_uint<20>>& tgt_rd0, tapa::ostream<ap_uint<20>>& tgt_rd1,
              tapa::ostream<ap_uint<21>>& src_rd0, tapa::ostream<ap_uint<21>>& src_rd1, tapa::ostream<ap_uint<12>>& buf_rd,
              tapa::ostream<Meta>& meta, tapa::ostream<ap_uint<13>>& sbslot, tapa::istream<bool>& credit, tapa::ostream<bool>& rq_ar) {
  // one pipelined loop over all arms (opt1: a loop per arm and per phase cost a pipeline fill / drain at every arm): an arm command is taken when the
  // previous arm is done; every iteration issues at most one request (resident row, beat or marker) while credits allow
  uint32_t inflight = 0; bool have = false, ending = false;
  unsigned kind = 0, w_s = 0, wo = 0, npop = 0, row = 0; uint32_t n = 0, r = 0, t = 0;
  ap_uint<20> in0 = 0, res0 = 0, tb = 0; ap_uint<16> mask = 0, rem = 0; bool buf = false, sbw = false; ap_uint<12> s0 = 0;
ARQ:
  while (!ending) {
#pragma HLS pipeline II = 1
    M0_JITTER();
    bool cr; if (credit.try_read(cr)) --inflight;
    if (!have) {
      ArmCmd c;
      if (arm.try_read(c)) {
        kind = c.range(109, 108); n = c.range(80, 61).to_uint(); w_s = c.range(40, 36); wo = c.range(105, 101); in0 = c.range(60, 41);
        res0 = c.range(19, 0); tb = c.range(100, 81); mask = c.range(35, 20); rem = mask; buf = c[106]; sbw = c[110]; s0 = c.range(122, 111);
        npop = kind == 1 ? w_s : (unsigned)popc16(mask); r = 0; t = 0; row = 0;
        have = kind >= 2 || npop != 0 || n != 0;   // an empty APPLY arm issues nothing
      }
    } else if (inflight < kCredits) {
      if (kind >= 2) {   // instruction end / queue end marker (and, for an instruction end, the performance token: the time of its last request)
        Meta m = 0; m.range(47, 46) = kind == 2 ? 1 : 2;
        if (kind == 2) rq_ar.write(true);
        meta.write(m); ++inflight; have = false; ending = kind == 3;
      } else if (r < npop) {   // resident row: TRSM from the ring, APPLY from the pool / source buffer (the lowest remaining mask row next)
        Meta m = 0; m[45] = 1; m[26] = r == 0;
        if (kind == 1) { m.range(44, 43) = 3; m.range(51, 48) = row; ++row; }
        else {
          unsigned lo = 0;
          for (int q = 15; q >= 0; --q) {
#pragma HLS unroll
            if (rem[q]) lo = q;
          }
          rem &= ap_uint<16>(rem - 1);
          m.range(42, 27) = mask; m.range(51, 48) = lo; m.range(44, 43) = buf ? 2 : (unsigned)res0[19];
          if (buf) buf_rd.write(ap_uint<12>(res0 + r)); else if (res0[19]) src_rd1.write(ap_uint<21>(res0 + r) | (ap_uint<21>(1) << 20)); else src_rd0.write(ap_uint<21>(res0 + r) | (ap_uint<21>(1) << 20));
        }
        meta.write(m); ++inflight; ++r; have = r < npop || n != 0;
      } else {   // beat
        Meta m = 0;
        if (kind == 1) {   // TRSM: in place, optionally into the source buffer
          const ap_uint<20> a = in0 + t;
          if (a[19]) src_rd1.write(a); else src_rd0.write(a);
          m.range(19, 0) = a; m.range(24, 20) = wo; m.range(44, 43) = (unsigned)a[19]; m[52] = 1; m[53] = sbw;
          if (sbw) sbslot.write(ap_uint<13>(ap_uint<12>(s0 + t)));
        } else {   // APPLY: target from the position stream
          const ap_uint<20> ta = tb + pos.read();
          if (buf) buf_rd.write(ap_uint<12>(in0 + t)); else if (in0[19]) src_rd1.write(in0 + t); else src_rd0.write(in0 + t);
          if (ta[19]) tgt_rd1.write(ta); else tgt_rd0.write(ta);
          m.range(19, 0) = ta; m.range(24, 20) = wo; m.range(44, 43) = buf ? 2 : (unsigned)in0[19];
        }
        meta.write(m); ++inflight; ++t; have = t < n;
      }
    }
  }
  while (inflight > 0) { credit.read(); --inflight; }   // collect every credit before leaving
}

// ---------------- Array: data side ----------------
// Subtract mode (APPLY): target <- target - tree(M x in) on the w_o lanes. Write mode (TRSM): vector <- tree(M x in) on the w lanes, in place, and into the
// source buffer when requested. At each instruction end the per-channel write counts go to CpTrack, which reports CP (ArrayExec counts the acks).
// The array in two tasks (link 2026-12-03: the 28-stage EXEC pipeline's stall enable fanned out to 25,475 flip-flops, the worst path of the design):
// ArrayExec reads meta and the data a beat needs (it may stall; it is small) and sends one Beat to ArrayCompute, whose pipeline is free-running
// (style = frp: no stall enable; HLS refuses frp for loops with non-blocking accesses, so ArrayCompute only does blocking reads of `beat`).
// Beat: [1:0] kind (0 compute, 1 resident row, 2 instruction end, 3 queue end) | [2] write mode | [3] source-buffer write | [4] clear M | [8:5] row |
//       [13:9] w_o | [33:14] target address | [45:34] source-buffer slot | [557:46] in (or the resident vector) | [1069:558] cur
typedef ap_uint<1070> Beat;
#ifndef M0_OUT_CREDITS
#define M0_OUT_CREDITS 120   // link6 (was 56); <= kAckFifo (the acks of the issued writes wait there) and <= the write FIFOs' depth
#endif
constexpr uint32_t kOutCredits = M0_OUT_CREDITS;   // <= the depth (kDeepFifo) of twr0, twr1, buf_wr
#ifndef M0_MUTANT_ACKFIFO
static_assert(M0_OUT_CREDITS <= M0_ACK_FIFO, "write acks must never fill their FIFOs (kAckFifo)");
static_assert(M0_CREDITS <= kDeepFifo && M0_OUT_CREDITS <= kDeepFifo, "credits must not exceed the response / write FIFO depth");
#endif
void ArrayExec(tapa::istream<Meta>& meta, tapa::istream<Word>& src0, tapa::istream<Word>& src1, tapa::istream<Word>& res0, tapa::istream<Word>& res1,
               tapa::istream<Word>& bufr, tapa::istream<Word>& tgt0, tapa::istream<Word>& tgt1, tapa::istream<Word>& inv, tapa::istream<ap_uint<13>>& sbslot,
               tapa::ostream<Beat>& beat, tapa::ostream<bool>& credit, tapa::istream<bool>& inv_end, tapa::ostream<bool>& rq, tapa::istream<uint32_t>& rs, tapa::ostream<Word>& perf,
               tapa::istream<bool>& ack0, tapa::istream<bool>& ack1, tapa::istream<bool>& bufack, tapa::istream<bool>& stop, tapa::ostream<CpMark>& snap, tapa::ostream<CpMark>& marks) {
  uint32_t n_apply = 0, n_trsm = 0, n_res = 0, n_marks = 0, n_idle = 0;   // performance counters: iterations of the loop (idle iterations do not stall it; blocked cycles inside a beat = total - sum)
  bool ending = false;
  // credit flow control of ArrayCompute's free-running outputs (docs/DECISIONS.md 2026-12-04): a free-running pipeline does not wait for a full output
  // stream (it holds the write; a floorplan relay FIFO then took the same item again and again: livelock), so no beat is sent unless every output stream
  // has room for it: writes issued per channel (pool group 0, pool group 1, source buffer) minus writes acknowledged <= kOutCredits <= the stream depth
  // (an acknowledged write has left the stream). The acknowledgements are counted here (this task replaces AckCount): cumulative snapshots to CpTrack.
  // The instruction-end marks go to CpTrack from here, with the counts of writes issued (CpTrack waits until the acks reach them).
  uint32_t is0 = 0, is1 = 0, isb = 0, ac0 = 0, ac1 = 0, acb = 0;
  bool room = true;   // computed at the end of an iteration for the next one (link6: the same-cycle compare drove meta's BRAM read address, -0.57 ns)
EXEC:
  for (;;) {
#pragma HLS pipeline II = 1
    M0_JITTER();
    bool a;
    if (ack0.try_read(a)) ++ac0;
    if (ack1.try_read(a)) ++ac1;
    if (bufack.try_read(a)) ++acb;
    snap.try_write((CpMark(acb) << 64) | (CpMark(ac1) << 32) | CpMark(ac0));   // dropping intermediate snapshots is harmless: they are cumulative
    // meta is read only when present: a blocking read of an empty `meta` stalls the whole pipeline, so the beats already in flight never wrote, their
    // acks (and the CP the next instruction waits for) never came: deadlock in cosim. The data reads are blocking: every request a meta entry refers to is
    // already issued by ArrayReq (credits keep the responses below the FIFO depths). A peek of `meta` with the read in a later stage let the next iteration
    // see the same entry again (RTL); an early `continue` became an inner spin loop.
    if (ending) break;
    if (room && !meta.empty()) {   // room: each channel below kOutCredits writes without ack (a beat writes at most one vector per channel)
      const Meta m = meta.read(); credit.write(true);
      const unsigned kind = m.range(47, 46), sel = m.range(44, 43);
      const ap_uint<20> ta = m.range(19, 0); const bool wmode = m[52], sbw = m[53];
      Beat b = 0; b.range(13, 9) = m.range(24, 20); b.range(33, 14) = ta; b[2] = wmode; b[4] = m[26]; b.range(8, 5) = m.range(51, 48);
      if (kind >= 1) {   // instruction end: its per-channel write counts to CpTrack; queue end
        b.range(1, 0) = kind == 2 ? 3 : 2; ending = kind == 2; ++n_marks;
        marks.write((CpMark(kind == 2 ? 1 : 0) << 96) | (CpMark(isb) << 64) | (CpMark(is1) << 32) | CpMark(is0));
      }
      else if (m[45]) {   // resident vector -> row of M (the first one of an arm clears M)
        ++n_res; b.range(1, 0) = 1;
        b.range(557, 46) = sel == 3 ? inv.read() : sel == 2 ? bufr.read() : sel == 1 ? res1.read() : res0.read();
        if (sel == 2) BRESP_GET();
      } else {
        if (wmode) ++n_trsm; else ++n_apply;
        const Word in = sel == 2 ? bufr.read() : sel == 1 ? src1.read() : src0.read();
        if (sel == 2) BRESP_GET();
        b.range(557, 46) = in; b.range(1069, 558) = wmode ? in : (ta[19] ? tgt1.read() : tgt0.read());
        if (sbw) { b[3] = 1; b.range(45, 34) = sbslot.read().range(11, 0); ++isb; }
        if (ta[19]) ++is1; else ++is0;
      }
      beat.write(b);
    } else ++n_idle;
    room = is0 - ac0 < kOutCredits && is1 - ac1 < kOutCredits && isb - acb < kOutCredits;   // this iteration's acks and writes; the next iteration's acks only add room
  }
  // the acknowledgements of the last writes, until CpTrack's stop; then the final snapshot (bit 96)
ACKTAIL:
  for (;;) {
#pragma HLS pipeline II = 1
    M0_JITTER();
    bool a;
    if (ack0.try_read(a)) ++ac0;
    if (ack1.try_read(a)) ++ac1;
    if (bufack.try_read(a)) ++acb;
    snap.try_write((CpMark(acb) << 64) | (CpMark(ac1) << 32) | CpMark(ac0));
    if (stop.try_read(a)) break;
  }
  snap.write(CpMark(1) << 96);
  const uint32_t t_end = tm_now(rq, rs);
  { uint32_t v[16] = {n_apply, n_trsm, n_res, n_marks, n_idle, t_end, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}; perf.write(perf_word(v)); }
  // after an abort the ring FIFO may still hold slots of DIAGs whose TRSM never ran: empty it up to Diag's end signal (no leftovers for the next invocation)
INVDRAIN:
  for (;;) { Word v; bool e; if (inv.try_read(v)) continue; if (inv_end.try_read(e)) { while (inv.try_read(v)) {} break; } }
}
void ArrayCompute(tapa::istream<Beat>& beat, tapa::ostream<PoolWr>& wr0, tapa::ostream<PoolWr>& wr1, tapa::ostream<ap_uint<12 + 512>>& buf_wr,
                  tapa::ostream<uint32_t>& nf_out) {
  float M[16][16];
#pragma HLS array_partition variable = M complete dim = 0
  for (int x = 0; x < 16; ++x) for (int k = 0; k < 16; ++k) M[x][k] = 0.0f;
  uint32_t nonfinite = 0;   // output lanes that are inf / NaN (LOG word 2; the golden counts the w_o lanes of every written vector)
CEXEC:
  for (;;) {
#pragma HLS pipeline II = 1 style = frp
#pragma HLS dependence variable = M inter false
    M0_JITTER();
    const Beat b = beat.read();
    const unsigned kind = b.range(1, 0); const bool wmode = b[2], sbw = b[3];
    const ap_uint<20> ta = b.range(33, 14); const unsigned wo = b.range(13, 9);
    const Word in = b.range(557, 46), cur = b.range(1069, 558);
    if (kind >= 2) {   // instruction end (the mark went to CpTrack from ArrayExec); queue end
      if (kind == 3) break;
    } else if (kind == 1) {
      const unsigned row = b.range(8, 5);
      for (int x = 0; x < 16; ++x) {
#pragma HLS unroll
        for (int k = 0; k < 16; ++k) {
#pragma HLS unroll
          const float old = b[4] ? 0.0f : M[x][k];
          M[x][k] = (x == (int)row) ? lane_f(in, k) : old;
        }
      }
    } else {
      Word out = cur; ap_uint<16> nf_vec = 0;
      for (int x = 0; x < 16; ++x) {
#pragma HLS unroll
        float p[16];
        for (int k = 0; k < 16; ++k) {
#pragma HLS unroll
          FMUL_V(pk, M[x][k], lane_f(in, k)); p[k] = pk;
        }
        TREE16_V(t, p);
        // unconditional (a lane >= w_o keeps cur): selects on 32 bits instead of a chain of selects on the 512-bit word (docs/TOOLCHAIN_NOTES.md 14)
        FSUB_V(rsub, lane_f(cur, x), t);
        const float r = wmode ? t : rsub;
        const bool act = x < (int)wo;
        const uint32_t rb = fbits(r);
        out.range(32 * x + 31, 32 * x) = act ? ap_uint<32>(rb) : cur.range(32 * x + 31, 32 * x);
        nf_vec[x] = act && (rb & 0x7F800000u) == 0x7F800000u;
      }
      nonfinite += popc16(nf_vec);
      const PoolWr wv = (PoolWr(out) << 20) | PoolWr(ta.range(18, 0));
      AUD_ISSUE(ta[19] ? 1 : 0, 0); if (ta[19]) { CREDIT_CHECK(wr1, 1); wr1.write(wv); } else { CREDIT_CHECK(wr0, 0); wr0.write(wv); }   // never full: credits (ArrayExec)
      if (sbw) { AUD_ISSUE(2, 0); CREDIT_CHECK(buf_wr, 2); buf_wr.write((ap_uint<12 + 512>(out) << 12) | ap_uint<12 + 512>(b.range(45, 34))); }
    }
  }
  nf_out.write(nonfinite);
}

// CP: an instruction counts once every write it issued is acknowledged. The three channels (pool group 0, pool group 1, source buffer) acknowledge in order
// each, not among themselves, so the counts are compared per channel (a total would let fast acks of a later instruction stand in for slow ones of an
// earlier one: CP too early, race found 2026-12-01). Two tasks, each without loop-carried control state in a pipeline (two pipelined single-task versions
// reported one instruction several times in the RTL: a flag, or the FIFO head, was read one stage before it was updated):
//  ArrayExec (II = 1; formerly the task AckCount): counts the acks, offers the cumulative counts {stop[96], buf[95:64], g1[63:32], g0[31:0]} whenever `snap` has room (dropping
//    intermediate snapshots is harmless: they are cumulative); after CpTrack's stop, one last snapshot with bit 96 set.
//  CpTrack (not pipelined, blocking): per mark, reads snapshots until every channel has reached the mark, then CP.
static uint32_t cp_stop(tapa::ostream<bool>& stop, uint32_t n) { stop.write(true); return n + 1; }
void CpTrack(tapa::istream<CpMark>& marks, tapa::istream<CpMark>& snap, tapa::ostream<bool>& stop, tapa::ostream<bool>& ev_cp, tapa::ostream<bool>& done,
             tapa::istream<uint32_t>& rs_ar, tapa::ostream<bool>& rq_cp, tapa::istream<uint32_t>& rs_cp, tapa::ostream<Word>& perf) {
  CpMark cur = 0;
  // performance counters: CP latency = time of the instruction's CP report - time of its last request (ArrayReq); the second time is requested right after the report and
  // read later (before CpTrack blocks again, or at the end), so the measurement does not delay the CPs
  uint32_t n_cp = 0, sum_lat = 0, max_lat = 0, min_lat = 0xFFFFFFFFu, npend = 0;
CPT:
  for (;;) {
    M0_JITTER();
    const CpMark mk = marks.read();
    if (mk[96]) break;   // queue end: every earlier instruction is reported
    if (npend >= 2) { const uint32_t ti = rs_ar.read(), tc = rs_cp.read(); const uint32_t l = tc - ti; ++n_cp; sum_lat += l; max_lat = l > max_lat ? l : max_lat; min_lat = l < min_lat ? l : min_lat; --npend; }
#if defined(M0_MUTANT_CP_NOWAIT)   // mutation: CP at the instruction end, without waiting for the write acks
    ;
#elif defined(M0_MUTANT_CP_TOTAL)   // mutation test of the stall switch (build.sh csim-mutant CP_TOTAL): the old total-acks rule that reported CP too early
    while (!(uint64_t(cur.range(31, 0).to_uint()) + cur.range(63, 32).to_uint() + cur.range(95, 64).to_uint() >= uint64_t(mk.range(31, 0).to_uint()) + mk.range(63, 32).to_uint() + mk.range(95, 64).to_uint())) cur = snap.read();
#else
    while (!(cur.range(31, 0) >= mk.range(31, 0) && cur.range(63, 32) >= mk.range(63, 32) && cur.range(95, 64) >= mk.range(95, 64))) cur = snap.read();
#endif
    AUD_EXPECT("CP", 0, 0, mk.range(31, 0).to_uint()); AUD_EXPECT("CP", 1, 0, mk.range(63, 32).to_uint()); AUD_EXPECT("CP", 2, 0, mk.range(95, 64).to_uint());
    ev_cp.write(true);
    rq_cp.write(true); ++npend;
  }
  while (npend > 0) { const uint32_t ti = rs_ar.read(), tc = rs_cp.read(); const uint32_t l = tc - ti; ++n_cp; sum_lat += l; max_lat = l > max_lat ? l : max_lat; min_lat = l < min_lat ? l : min_lat; --npend; }
  { uint32_t v[16] = {n_cp, sum_lat, max_lat, n_cp ? min_lat : 0u, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}; perf.write(perf_word(v)); }
  const uint32_t go = cp_stop(stop, n_cp);   // the stop request is written inside a function whose result the snapshot drain depends on (see drain_counters)
  for (;;) { const CpMark x = snap.read(); if (x[96] && go != 0) break; }   // up to ArrayExec's last snapshot: no leftovers
  done.write(true);
}

// source buffer: writes (from TRSM in write mode, acknowledged) and reads (APPLY with sb_en); ordering between them is guaranteed by the CP waits
void SrcBuf(tapa::istream<ap_uint<12 + 512>>& wr, tapa::ostream<bool>& wack, tapa::istream<ap_uint<12>>& rd, tapa::ostream<Word>& resp) {
  static Word buf[kSrcBufAddrs];
#pragma HLS bind_storage variable = buf type = ram_t2p impl = uram
SRCBUF:
  for (;;) {
#pragma HLS pipeline II = 1
#pragma HLS dependence variable = buf inter false
    M0_JITTER();
    ap_uint<12 + 512> w; if (wr.try_read(w)) { buf[w.range(11, 0)] = w >> 12; AUD_DONE(2, 0); CREDIT_CHECK(wack, 2); wack.write(true); }
    // no full() test: ArrayReq's read credits keep resp from filling (bresp is 2 x kDeepFifo deep, see M0); the test before the write was a loop-carried dependence (II = 2, link8)
    ap_uint<12> a; if (rd.try_read(a)) { CREDIT_CHECK(resp, 2); BRESP_PUT(); resp.write(buf[a]); }
  }
}

// ---------------- Diag: DIAGQ decode and waits, w x w LU without pivoting, the two triangular inverses (docs/ARITH_ORDER.md section 3) ----------------
// The inverses go into the ring FIFO `inv`: the w rows of the column-panel matrix (row j = column j of U^-1), then the w rows of L^-1.
// ---------------- Diag in two tasks (opt1, Q4 second part): DiagFront decodes the DIAGQ, waits on the counters and reads the next diagonal block from the
// pool while DiagBack factors the previous one (the block read was on every DIAG's critical path). DiagFront -> DiagBack: one item per word, `DBlk`:
// header [512] = 1 with kind [91:90] (0 DIAG: w [4:0], pool [24:5], col0 [56:25]; then w rows with [512] = 0; 1 END: DiagFront's wait counters
// [287:128] + blocked waits [319:288]; 2 queue position [88:57] for the heartbeat, sent before the waits).
typedef ap_uint<513> DBlk;
static uint32_t df_finish(tapa::ostream<DBlk>& blk, WaitAcc& wa, tapa::ostream<bool>& rq, tapa::istream<uint32_t>& rs) {
  wacc_resolve(wa, rs); const uint32_t t_end = tm_now(rq, rs);
  DBlk e = 0; e[512] = 1; e.range(91, 90) = 1;
  for (int k = 0; k < 5; ++k) e.range(128 + 32 * k + 31, 128 + 32 * k) = wa.cyc[k];
  e.range(319, 288) = wa.nblocked; blk.write(e);
  return t_end;
}
void DiagFront(tapa::istream<U32>& words, tapa::istream<Cnt>& cnt, tapa::ostream<ap_uint<20>>& rd0, tapa::ostream<ap_uint<20>>& rd1, tapa::istream<Word>& resp0,
               tapa::istream<Word>& resp1, tapa::ostream<DBlk>& blk, tapa::ostream<ErrRec>& err, tapa::ostream<bool>& rq, tapa::istream<uint32_t>& rs,
               uint32_t beats, uint32_t group_addrs) {
  Cnt latest = 0; uint32_t nwords = 0; WaitAcc wa; wacc_init(wa);
DFQ:
  for (;;) {
    M0_JITTER();
    poll(cnt, latest); if (latest[161]) break;
    const uint32_t pos0 = nwords; U32 w0, wt[2] = {0, 0};
    { DBlk p = 0; p[512] = 1; p.range(91, 90) = 2; p.range(88, 57) = pos0; blk.write(p); }   // queue position for the heartbeat (before the wait)
    unsigned bad = read_head(words, nwords, w0, wt);
    const unsigned op = w0 >> 28, nw = (w0 >> 26) & 3;
    if (!bad && op > 1) bad = 4;
    U32 col0 = 0, dwp = 0;
    if (!bad && op == 1) {
      col0 = words.read(); dwp = words.read(); nwords += 2;
      const unsigned ww = (w0 >> 20) & 31, dw = dwp & 31;
      if (dwp >> 6) bad = 4; else if (ww < 1 || ww > 16 || dw < 1 || dw > ww) bad = 8;
    }
    if (bad) { err.write((ErrRec(pos0) << 32) | ErrRec(bad)); break; }
    const int w = (w0 >> 20) & 31; const ap_uint<20> pa = w0 & 0xFFFFF; const bool g1 = pa[19];
    wacc_resolve(wa, rs);
    // the counter waits as one pipelined loop (opt1, CP latency: the shared wait function with its blocking time request and an II = 2 loop took ~32 cycles
    // from the counter broadcast to the block read). The blocked time is measured with two time requests whose answers are read at the next wait.
    bool timed = false; unsigned bind = 0;
  DFW:
    for (;;) {
#pragma HLS pipeline II = 1
      M0_JITTER();
      if (latest[161]) break;
      bool ok = true; unsigned bc = 0;
      for (int k = 0; k < 2; ++k) if (k < (int)nw) { const unsigned c = wt[k] >> 29; const uint32_t v = (wt[k] & 0x1FFFFFFFu).to_uint(); const bool sat = c < 5 && cnt_of(latest, c) >= v; if (!sat) { ok = false; bc = c; } }
      if (ok) break;
      if (!timed) { rq.write(true); timed = true; bind = bc; ++wa.nblocked; }
      Cnt cc; if (cnt.try_read(cc)) latest = cc;
    }
    if (timed) { rq.write(true); wa.pw = true; wa.id = bind < 5 ? bind : 0; }
    if (latest[161]) break;
    if (op == 0) break;
    if ((pa & 0x7FFFF).to_uint() + unsigned(w) > group_addrs) { err.write((ErrRec(pos0) << 32) | ErrRec(8)); break; }
    DBG("DIAG w=%d pool=%x col0=%u\n", w, pa.to_uint(), col0.to_uint());
    { DBlk h = 0; h[512] = 1; h.range(4, 0) = w; h.range(24, 5) = pa; h.range(56, 25) = col0; blk.write(h); }
    // the block: requests and responses advance independently (a blocking read in the request's iteration lets HLS schedule both in one state,
    // which stalls the request forever: RTL deadlock that software simulation does not show)
    int issued = 0, got = 0;
  DREAD:
    while (got < w) {
#pragma HLS pipeline II = 1
      M0_JITTER();
      if (issued < w) { const ap_uint<20> ad = pa.range(18, 0) + issued; if (g1 ? rd1.try_write(ad) : rd0.try_write(ad)) ++issued; }
      Word v; if (g1 ? resp1.try_read(v) : resp0.try_read(v)) { blk.write(DBlk(v)); ++got; }
    }
  }
  const uint32_t after = df_finish(blk, wa, rq, rs) >> 31;   // END (with the wait counters) to DiagBack, before the drains (see drain_counters)
  drain_words(words, nwords + after, beats); drain_counters(cnt, after);
}
static uint32_t db_finish(tapa::ostream<bool>& inv_end, tapa::ostream<Rec>& piv_rec, tapa::ostream<bool>& done, WaitAcc& wa, const DBlk& e, tapa::ostream<bool>& rq,
                          tapa::istream<uint32_t>& rs, tapa::ostream<Word>& perf, uint32_t nonfinite, uint32_t n_diag) {
  inv_end.write(true); piv_rec.write(0);
  wacc_resolve(wa, rs); const uint32_t t_end = tm_now(rq, rs);
  uint32_t v[16] = {e.range(159, 128).to_uint(), e.range(191, 160).to_uint(), e.range(223, 192).to_uint(), e.range(255, 224).to_uint(), e.range(287, 256).to_uint(),
                    e.range(319, 288).to_uint(), t_end, n_diag, wa.busy, wa.b_rd, wa.b_lu, wa.b_inv, nonfinite, 0, 0, 0};   // word 12: non-finite values (LOG word 2)
  perf.write(perf_word(v));
  done.write(true);
  return t_end;
}
void DiagBack(tapa::istream<DBlk>& blk, tapa::ostream<PoolWr>& wr0, tapa::ostream<PoolWr>& wr1, tapa::istream<bool>& ack0, tapa::istream<bool>& ack1,
              tapa::ostream<Word>& inv, tapa::ostream<bool>& inv_end, tapa::ostream<bool>& ev_dg, tapa::ostream<Rec>& piv_rec, tapa::ostream<bool>& done,
              tapa::ostream<bool>& rq, tapa::istream<uint32_t>& rs, tapa::ostream<Word>& perf, uint32_t pivot_floor, uint32_t pivot_mode) {
  // a DIAG does not wait for the write acknowledgements of its L\U rows: DG counts in issue order when a DIAG's rows have landed (queue of the DIAGs with
  // writes in flight: group, cumulative writes of that group up to this DIAG); the acknowledgements are collected while waiting for the next block
  constexpr int kDgq = 8; bool dq_g[kDgq]; uint32_t dq_n[kDgq]; int dq_h = 0, dq_c = 0; uint32_t ack_g0 = 0, ack_g1 = 0, iss_g0 = 0, iss_g1 = 0;
#define DG_DRAIN() do { bool ak_; if (ack0.try_read(ak_)) ++ack_g0; if (ack1.try_read(ak_)) ++ack_g1; \
    if (dq_c > 0 && (dq_g[dq_h] ? ack_g1 : ack_g0) >= dq_n[dq_h]) { AUD_EXPECT("DG", dq_g[dq_h] ? 1 : 0, 3, dq_n[dq_h]); ev_dg.write(true); dq_h = (dq_h + 1) % kDgq; --dq_c; } } while (0)
  uint32_t nonfinite = 0; WaitAcc wa; wacc_init(wa); uint32_t n_diag = 0; DBlk endw = 0;   // golden diag_unit: non-finite pivots, then every entry of L\U, L^-1, U^-1 (w x w)
  float a[16][16], li[16][16], ui[16][16], ut[16][16], r[16];
#pragma HLS array_partition variable = a complete dim = 2
#pragma HLS array_partition variable = li complete dim = 2
#pragma HLS array_partition variable = ui complete dim = 2
#pragma HLS array_partition variable = ut complete dim = 0
#pragma HLS array_partition variable = r complete
DBQ:
  for (;;) {
    M0_JITTER();
    DBlk h = 0; bool gh = false;
  DBWAIT:
    while (!gh) { DG_DRAIN(); gh = blk.try_read(h); }   // the next item; acknowledgements meanwhile
    const unsigned hk = h.range(91, 90);
    if (hk == 2) { HB_POS(perf, h.range(88, 57).to_uint()); continue; }
    if (hk == 1) { endw = h; break; }
    wacc_resolve(wa, rs);
    ++n_diag; rq.write(true);   // compute start (answer read later)
    const int w = h.range(4, 0); const ap_uint<20> pa = h.range(24, 5); const bool g1 = pa[19]; const U32 col0 = h.range(56, 25);
  DBROWS:
    for (int got = 0; got < w; ++got) {
#pragma HLS pipeline II = 1
      const DBlk v = blk.read();
      for (int j = 0; j < 16; ++j) a[got][j] = ffrom(v.range(32 * j + 31, 32 * j).to_uint());
    }
    rq.write(true);   // block rows received (answer read later)
    // D1 (docs/DECISIONS.md 2026-12-02): every entry gets the same operations in the same order as the golden diag_unit; the independent index runs on 16 lanes.
    // LU: step k = pivot rule and reciprocal, then one row i > k per cycle: l = a[i][k] r_k, a[i][j] = a[i][j] - l a[k][j] on the lanes j > k
    if (w == 1) {   // fast path (80%+ of the DIAGs): L\U = p, L^-1 = 1, U^-1 = 1/p; the same operations as the general path for w = 1 (D1 first version: 79 cycles)
      unsigned kd; const float p = pivot_rule(a[0][0], pivot_floor, pivot_mode != 0, kd);
      if (kd) piv_rec.write((Rec(kd) << 32) | Rec(col0));
      if (kd == 2) ++nonfinite;
      const float rk = FDIV_I(1.0f, p); a[0][0] = p; r[0] = rk; li[0][0] = 1.0f; ui[0][0] = rk; ut[0][0] = rk;
      rq.write(true); rq.write(true);   // LU done, inverses done (the phase split stays 5 answers per DIAG)
    } else {
  DLU:
    for (int k = 0; k < w; ++k) {
      unsigned kd; const float p = pivot_rule(a[k][k], pivot_floor, pivot_mode != 0, kd);
      if (kd) piv_rec.write((Rec(kd) << 32) | Rec(col0 + k));
      if (kd == 2) ++nonfinite;
      a[k][k] = p; const float rk = FDIV_I(1.0f, p); r[k] = rk;
      float ak[16];
#pragma HLS array_partition variable = ak complete
      for (int j = 0; j < 16; ++j) {
#pragma HLS unroll
        ak[j] = a[k][j];
      }
    DLU_ROW:
      for (int i = k + 1; i < w; ++i) {
#pragma HLS pipeline II = 1
#pragma HLS dependence variable = a inter false
        FMUL_V(l, a[i][k], rk);
        for (int j = 0; j < 16; ++j) {
#pragma HLS unroll
          FMUL_V(pr, l, ak[j]); FSUB_V(nv, a[i][j], pr);
          a[i][j] = j > k ? nv : j == k ? l : a[i][j];
        }
      }
    }
    rq.write(true);   // LU done
    // the two triangular inverses together: step s = row s of L^-1 and row w-1-s of U^-1, both s products per lane (k ascending), lanes = columns j:
    // li[i][j] = 0 - sum_{k=j}^{i-1} a[i][k] li[k][j] (j < i);  ui[i][j] = (0 - sum_{k=i+1}^{j} a[i][k] ui[k][j]) r_i (j > i); ut = ui transposed for the column panel
  DINV:
    for (int s = 0; s < w; ++s) {
      const int il = s, iu = w - 1 - s;
      float accl[16], accu[16];
#pragma HLS array_partition variable = accl complete
#pragma HLS array_partition variable = accu complete
      for (int j = 0; j < 16; ++j) {
#pragma HLS unroll
        accl[j] = 0.0f; accu[j] = 0.0f;
      }
    DINV_K:
      for (int t = 0; t <= s; ++t) {   // t < s: the products; t = s: the step's results (inside the pipeline: 16 multipliers side by side; outside it HLS shared one: 85 cycles per step)
#pragma HLS pipeline
#pragma HLS dependence variable = li inter false
#pragma HLS dependence variable = ui inter false
#pragma HLS dependence variable = ut inter false
        if (t < s) {
          const int kl = t, ku = iu + 1 + t;
          const float al = a[il][kl], au = a[iu][ku];
          for (int j = 0; j < 16; ++j) {
#pragma HLS unroll
            // an inactive lane subtracts +0 instead of keeping its value (the select off the carried chain): x - (+0) = x exactly for every x the accumulator
            // can hold (+-0, normal, inf, canonical NaN; never subnormal after FTZ). L^-1 lane j starts at k = j (before: +0 - +0 = +0); U^-1 lane j ends at k = j
            FMUL_V(pl, al, li[kl][j]); FMUL_V(pu, au, ui[ku][j]);
            const float ol = kl >= j ? pl : 0.0f, ou = ku <= j ? pu : 0.0f;
            FSUB_V(nl, accl[j], ol); FSUB_V(nu, accu[j], ou); accl[j] = nl; accu[j] = nu;
          }
        } else {
          const float ri = r[iu];
          for (int j = 0; j < 16; ++j) {
#pragma HLS unroll
            li[il][j] = j < il ? accl[j] : j == il ? 1.0f : 0.0f;
            FMUL_V(uv, accu[j], ri);
            const float u = j > iu ? uv : j == iu ? ri : 0.0f;
            ui[iu][j] = u; ut[j][iu] = u;
          }
        }
      }
    }
    rq.write(true);   // inverses done
    }
  DOUT:
    for (int i = 0; i < w; ++i) {   // L\U back into the pool (lanes >= w: zero) and the column panel M[i][k] = U^-1[k][i]; non-finite entries of L\U and U^-1
#pragma HLS pipeline II = 1
      Word v = 0, c = 0; ap_uint<16> nfa = 0, nfu = 0;
      for (int j = 0; j < 16; ++j) {
#pragma HLS unroll
        const float x = j < w ? a[i][j] : 0.0f, y = j < w ? ut[i][j] : 0.0f;
        SET_LANE(v, j, x); SET_LANE(c, j, y);
        nfa[j] = j < w && (fbits(x) & 0x7F800000u) == 0x7F800000u; nfu[j] = j < w && (fbits(y) & 0x7F800000u) == 0x7F800000u;
      }
      nonfinite += popc16(nfa) + popc16(nfu);
      const ap_uint<20> ad = pa.range(18, 0) + i;
      AUD_ISSUE(g1 ? 1 : 0, 3); if (g1) wr1.write((PoolWr(v) << 20) | PoolWr(ad)); else wr0.write((PoolWr(v) << 20) | PoolWr(ad));
      inv.write(c);
    }
  DOUT_L:
    for (int i = 0; i < w; ++i) {   // row panel: M[i][k] = L^-1[i][k]; non-finite entries of L^-1
#pragma HLS pipeline II = 1
      Word v = 0; ap_uint<16> nfl = 0;
      for (int j = 0; j < 16; ++j) {
#pragma HLS unroll
        const float x = j < w ? li[i][j] : 0.0f; SET_LANE(v, j, x); nfl[j] = j < w && (fbits(x) & 0x7F800000u) == 0x7F800000u;
      }
      nonfinite += popc16(nfl);
      inv.write(v);
    }
    if (g1) iss_g1 += w; else iss_g0 += w;
#ifdef M0_MUTANT_DG_EARLY   // mutation: DG counts when the L\U vectors are issued, before their write acks
    AUD_EXPECT("DG", g1 ? 1 : 0, 3, g1 ? iss_g1 : iss_g0);
    ev_dg.write(true);
#else
    while (dq_c == kDgq) DG_DRAIN();   // queue full: wait for the oldest
    { const int tl = (dq_h + dq_c) % kDgq; dq_g[tl] = g1; dq_n[tl] = g1 ? iss_g1 : iss_g0; ++dq_c; }
    DG_DRAIN();
#endif
    rq.write(true); wa.pc = true;   // compute end
  }
DGTAIL:
  while (dq_c > 0) DG_DRAIN();   // every DIAG's rows landed (also after an abort: no acknowledgements left in the streams)
#undef DG_DRAIN
  db_finish(inv_end, piv_rec, done, wa, endw, rq, rs, perf, nonfinite, n_diag);
}

// ---------------- Timer: the cycle counter of the performance counters (docs/ISA_v0.2_DELTA.md section 6). Nine clients each own a request / response pair
// (a token in, the cycle count out); `stop` (from Log, after every unit is done) ends it. The units use the answers only for statistics.
void Timer(tapa::istream<bool>& r0, tapa::ostream<uint32_t>& s0, tapa::istream<bool>& r1, tapa::ostream<uint32_t>& s1, tapa::istream<bool>& r2, tapa::ostream<uint32_t>& s2,
           tapa::istream<bool>& r3, tapa::ostream<uint32_t>& s3, tapa::istream<bool>& r4, tapa::ostream<uint32_t>& s4, tapa::istream<bool>& r5, tapa::ostream<uint32_t>& s5,
           tapa::istream<bool>& r6, tapa::ostream<uint32_t>& s6, tapa::istream<bool>& r7, tapa::ostream<uint32_t>& s7, tapa::istream<bool>& r8, tapa::ostream<uint32_t>& s8,
           tapa::istream<bool>& stop) {
  uint32_t cyc = 0;
TIMER:
  for (;;) {
#pragma HLS pipeline II = 1
    M0_JITTER();
    bool b;
    if (r0.try_read(b)) s0.write(cyc);
    if (r1.try_read(b)) s1.write(cyc);
    if (r2.try_read(b)) s2.write(cyc);
    if (r3.try_read(b)) s3.write(cyc);
    if (r4.try_read(b)) s4.write(cyc);
    if (r5.try_read(b)) s5.write(cyc);
    if (r6.try_read(b)) s6.write(cyc);
    if (r7.try_read(b)) s7.write(cyc);
    if (r8.try_read(b)) s8.write(cyc);
    if (stop.try_read(b)) break;
    ++cyc;
  }
}

// ---------------- Log: header (ISA_v0.1 10.2) and the zero-pivot records from byte 4160 ----------------
void Log(tapa::istream<FinalCnt>& final_cnt, tapa::istream<Rec>& rec_mem, tapa::istream<Rec>& rec_diag, tapa::istream<Word>& pp0, tapa::istream<Word>& pp1,
         tapa::istream<uint32_t>& nf_exec, tapa::istream<Word>& pf_md, tapa::istream<Word>& pf_ce, tapa::istream<Word>& pf_dg,
         tapa::istream<Word>& pf_ld, tapa::istream<Word>& pf_st, tapa::istream<Word>& pf_ex, tapa::istream<Word>& pf_cp, tapa::ostream<bool>& rq, tapa::istream<uint32_t>& rs, tapa::ostream<bool>& tstop,
         tapa::mmap<Word> log) {
  uint32_t nrec = 0, nonfinite = 0; bool em = false, ed = false; Word cur = 0;   // nonfinite: PIVCHK pivots (records of kind 2 from MEMQ) + ArrayExec and Diag counts
  // heartbeat ring (ISA_v0.1 10.2): every 2^M0_HB_SHIFT cycles slot (seq mod 64) at LOG word 1 + slot gets seq, cycles (64 bit), LD ST CP, the MEMQ / COMPQ
  // positions, DG, the DIAGQ position, SR. Counter snapshots come from Sched on final_cnt (end bit 0; the final counts have it set), queue positions from the
  // decoders on their perf streams (lane 15 = kHbPosMagic; the final perf word is the other kind). Time from the Timer without blocking (request, then poll).
  Cnt snap = 0, c = 0; ap_uint<128> ei = 0; bool gotc = false; Word ppw0 = 0, ppw1 = 0;   // ppw: latest pool counters (group 0, 1)
  uint32_t qpos[3] = {0, 0, 0}; Word pfw[7]; bool gotp[7] = {false, false, false, false, false, false, false};
  uint64_t t64 = 0, next_hb = 1ull << M0_HB_SHIFT; uint32_t tlast = 0, seq = 0; bool tpend = false;
LOGLOOP:
  while (!(em && ed && gotc && gotp[0] && gotp[1] && gotp[2] && gotp[3] && gotp[4] && gotp[5] && gotp[6])) {
    M0_JITTER();
    Rec r; bool got = false;
    if (!em && rec_mem.try_read(r)) { if (r == 0) em = true; else { got = true; nonfinite += r.range(63, 32) == 2; } }
    else if (!ed && rec_diag.try_read(r)) { if (r == 0) ed = true; else got = true; }
    if (got) {
      const unsigned slot = nrec & 7; cur.range(64 * slot + 63, 64 * slot) = r; ++nrec;
      if ((nrec & 7) == 0) { log[65 + (nrec >> 3) - 1] = cur; cur = 0; }
    }
    FinalCnt x;
    if (!gotc && final_cnt.try_read(x)) { if (x[160]) { c = x.range(161, 0); ei = x.range(289, 162); gotc = true; } else snap = x.range(161, 0); }
    Word w;
    if (!gotp[0] && pf_md.try_read(w)) { if (w.range(511, 480) == kHbPosMagic) qpos[0] = w.range(31, 0); else { pfw[0] = w; gotp[0] = true; } }
    if (!gotp[1] && pf_ce.try_read(w)) { if (w.range(511, 480) == kHbPosMagic) qpos[1] = w.range(31, 0); else { pfw[1] = w; gotp[1] = true; } }
    if (!gotp[2] && pf_dg.try_read(w)) { if (w.range(511, 480) == kHbPosMagic) qpos[2] = w.range(31, 0); else { pfw[2] = w; gotp[2] = true; } }
    if (!gotp[3] && pf_ld.try_read(w)) { pfw[3] = w; gotp[3] = true; }
    if (!gotp[4] && pf_st.try_read(w)) { pfw[4] = w; gotp[4] = true; }
    if (!gotp[5] && pf_ex.try_read(w)) { pfw[5] = w; gotp[5] = true; }
    if (!gotp[6] && pf_cp.try_read(w)) { pfw[6] = w; gotp[6] = true; }
    uint32_t t;
    if (!tpend) { rq.write(true); tpend = true; }
    else if (rs.try_read(t)) {
      tpend = false; t64 += uint32_t(t - tlast); tlast = t;
      if (t64 >= next_hb) {
        ++seq; next_hb += 1ull << M0_HB_SHIFT;
        uint32_t v[16] = {seq, uint32_t(t64), uint32_t(t64 >> 32), cnt_of(snap, 0), cnt_of(snap, 1), cnt_of(snap, 2), qpos[0], qpos[1], cnt_of(snap, 3), qpos[2], cnt_of(snap, 4), 0, 0, 0, 0, 0};
        log[1 + (seq & 63)] = perf_word(v);
      }
    }
  }
  if (nrec & 7) log[65 + (nrec >> 3)] = cur;
  if (tpend) { uint32_t t = 0; bool g = false; while (!g) g = rs.try_read(t); }   // the outstanding time answer, before tm_now below
  const uint32_t np = pfw[4].range(32 * 6 + 31, 32 * 6).to_uint(); Word h = 0;   // PIVCHK count: word 6 of MemStore's performance word
  const uint32_t status = ei.range(7, 0).to_uint();
  nonfinite += nf_exec.read() + pfw[2].range(32 * 12 + 31, 32 * 12).to_uint();   // Diag's count: word 12 of its performance word
  h.range(31, 0) = status ? status : (nonfinite ? 3u : 1u); h.range(63, 32) = nrec; h.range(95, 64) = nonfinite;   // bit0 done only when no queue reported an error, bit1 non-finite (as the golden); word 2
  h.range(127, 96) = cnt_of(c, 0); h.range(159, 128) = cnt_of(c, 1); h.range(191, 160) = cnt_of(c, 2);   // words 3, 4, 5: final LD, ST, CP
  h.range(223, 192) = ei.range(63, 32); h.range(255, 224) = ei.range(95, 64);                              // words 6, 7: MEMQ / COMPQ error position
  h.range(319, 288) = cnt_of(c, 3); h.range(351, 320) = ei.range(127, 96); h.range(383, 352) = cnt_of(c, 4);   // words 9 DG, 10 DIAGQ error position, 11 SR
  h.range(415, 384) = np;                                                                                   // word 12: PIVCHK count
  h.range(287, 256) = seq; if (seq > 64) h[4] = 1;   // word 8: heartbeats written; status bit4: the ring wrapped (not compared with the golden)
  // performance block (docs/ISA_v0.2_DELTA.md section 6): the final heartbeat slot (LOG slot 0, bytes 64-127) and one slot per unit, over heartbeat slots 0-7
  for (int k = 0; k < 7; ++k) log[2 + k] = pfw[k];
  ppw0 = pp0.read(); ppw1 = pp1.read(); log[9] = ppw0; log[10] = ppw1;   // pool counters of groups 0 and 1 (performance slots 8, 9; over heartbeat slots 8, 9)
  const uint32_t t_total = tm_now(rq, rs); tstop.write(true);
  { uint32_t v[16] = {1, t_total, 0, cnt_of(c, 0), cnt_of(c, 1), cnt_of(c, 2), 0, 0, cnt_of(c, 3), 0, cnt_of(c, 4), 0, 0, 0, 0, 0x50455246u}; log[1] = perf_word(v); }   // seq 1, cycles (low, high), LD ST CP, DG, SR; word 15 = "PERF"
  log[0] = h;
}

// ---------------- top ----------------
void M0(tapa::mmap<Word> fact_rd, tapa::mmap<Word> fact_wr, tapa::mmap<Word> memq, tapa::mmap<Word> compq, tapa::mmap<Word> diagq, tapa::mmap<Word> log,
        uint32_t memq_beats, uint32_t compq_beats, uint32_t diagq_beats, uint32_t fact_beats, uint32_t pool_group_addrs, uint32_t pivot_floor, uint32_t pivot_mode) {
  tapa::stream<ErrRec, 2> err_m("err_m"), err_c("err_c"), err_d("err_d");
  tapa::stream<U32, kDeepFifo> mwords("mwords"), cwords("cwords"), dwords("dwords");
  tapa::stream<bool, 8> ev_ld("ev_ld"), ev_st("ev_st"), ev_sr("ev_sr"), ev_cp("ev_cp"), ev_dg("ev_dg");
  tapa::stream<bool, 2> load_done("load_done"), store_done("store_done"), exec_done("exec_done"), diag_done("diag_done");
  tapa::stream<Cnt, 2> cnt_mem("cnt_mem"), cnt_comp("cnt_comp"), cnt_diag("cnt_diag");
  tapa::stream<FinalCnt, 2> final_cnt("final_cnt");
  tapa::stream<Word, 2> pp0("pp0"), pp1("pp1");   // pool counters -> Log (one word per invocation, at MemStore's end marker)
  tapa::stream<MemCmd, 8> lcmd("lcmd"), scmd("scmd");
  tapa::stream<Word, 16> piv_data("piv_data");
  tapa::stream<Rec, 16> rec_mem("rec_mem"), rec_diag("rec_diag");
  tapa::stream<PivKinds, 4> piv_kinds("piv_kinds");
  tapa::stream<PivRaw, 4> piv_raw("piv_raw");
  tapa::stream<uint32_t, 2> nf_exec("nf_exec");
  tapa::stream<DBlk, 32> dblk("dblk");   // DiagFront -> DiagBack (a block runs ahead; the Diag timer pair rq_ld / rs_ld went from MemLoad to DiagFront)
  // performance counters: Timer request / response pairs of MemDecode (md), CompEngine (ce), Diag (dg), MemLoad (ld), MemStore (st), ArrayExec (ex), Log (lg); one report word per unit
  tapa::stream<bool, 2> rq_md("rq_md"), rq_ce("rq_ce"), rq_dg("rq_dg"), rq_ld("rq_ld"), rq_st("rq_st"), rq_ex("rq_ex"), rq_lg("rq_lg"), rq_ar("rq_ar"), rq_cp("rq_cp"), tstop("tstop");
  // depth 4: a unit may have up to 3 requests outstanding (Diag: a wait end and the compute start and end); a full response stream would stall Timer, and with it every client
  tapa::stream<StoreReq, 4> sq01("sq01"), sq02("sq02"), sq11("sq11"), sq12("sq12");   // pool arbiter -> stores 1, 2 of each group
  tapa::stream<Beat, 4> abeat("abeat");   // ArrayExec -> ArrayCompute
  tapa::stream<PoolTag, kDeepFifo> ptag0("ptag0"), ptag1("ptag1");   // granted pairs in issue order (bounds the requests in flight)
  tapa::stream<StoreResp, 2 * kDeepFifo> sp01("sp01"), sp02("sp02"), sp11("sp11"), sp12("sp12");   // > tag depth + store pipeline: a store never blocks on its answer
  tapa::stream<uint32_t, 8> rs_dg("rs_dg");   // Diag: up to 6 answers pending (a wait's t1, five compute times)
  tapa::stream<uint32_t, 4> rs_md("rs_md"), rs_ce("rs_ce"), rs_ld("rs_ld"), rs_st("rs_st"), rs_ex("rs_ex"), rs_lg("rs_lg"), rs_cp("rs_cp");
  tapa::stream<uint32_t, 128> rs_ar("rs_ar");   // the answers for ArrayReq's tokens wait here until the instruction's CP (at most 32 in the meta FIFO + 64 marks); Timer must never block on it
  tapa::stream<Word, 2> pf_md("pf_md"), pf_ce("pf_ce"), pf_dg("pf_dg"), pf_ld("pf_ld"), pf_st("pf_st"), pf_ex("pf_ex"), pf_cp("pf_cp");
  tapa::stream<PoolWr, 8> mwr0("mwr0"), mwr1("mwr1"), dwr0("dwr0"), dwr1("dwr1");
  tapa::stream<PoolWr, kDeepFifo> twr0("twr0"), twr1("twr1");   // >= kOutCredits
  tapa::stream<bool, kDeepFifo> mack0("mack0"), mack1("mack1"), dack0("dack0"), dack1("dack1");
  tapa::stream<bool, kAckFifo> tack0("tack0"), tack1("tack1"), bufack("bufack");   // array write acks: < 128 deep (SRL, short read latency; CP path), >= kOutCredits: never full
  tapa::stream<ap_uint<20>, 8> mrd0("mrd0"), mrd1("mrd1"), trd0("trd0"), trd1("trd1"), drd0("drd0"), drd1("drd1");
  tapa::stream<ap_uint<21>, 8> srd0("srd0"), srd1("srd1");
  tapa::stream<Word, kDeepFifo> mresp0("mresp0"), mresp1("mresp1"), tresp0("tresp0"), tresp1("tresp1"), sresp0("sresp0"), sresp1("sresp1"), rresp0("rresp0"), rresp1("rresp1"),
                        dresp0("dresp0"), dresp1("dresp1");
  // link8: SrcBuf writes its answers without a full() test (II = 1), so bresp must never fill. Bound of its occupancy (answers written, not yet read):
  // every answer belongs to a meta entry ArrayReq wrote with a buf_rd; ArrayReq keeps <= kCredits (128) entries without a credit, and ArrayExec returns the
  // credit when it reads the entry, in the iteration that reads the answer (EXEC pipeline, depth 4: <= 4 iterations between the meta read and the answer
  // read). Answers still in SrcBuf's pipeline or requests in buf_rd are not in bresp. So occupancy <= 128 + 4 = 132 (software simulation: <= 128 + 1,
  // measured and printed as "bresp max occupancy"); 256 deep keeps a margin of 124 for a deeper EXEC pipeline (same 8 BRAM36 as 128 at 512 bits).
  // docs/TOOLCHAIN_NOTES.md 15.11.
  tapa::stream<Word, 2 * kDeepFifo> bresp("bresp");
  tapa::stream<Word, 256> inv("inv");
  tapa::stream<bool, 2> inv_end("inv_end");                     // the inverse ring buffer: R = 8 slots x 32 vectors
  tapa::stream<bool, kDeepFifo> credit("credit");
  tapa::stream<CpMark, kDeepFifo> cpmarks("cpmarks");                  // deeper than ArrayExec's EXEC pipeline (62 stages): a full `cpmarks` stalls the
                                                                // whole pipeline, and with it writes CpTrack is waiting for (keep > EXEC depth)
  tapa::stream<CpMark, 2> acksnap("acksnap"); tapa::stream<bool, 2> ackstop("ackstop");
  tapa::stream<ArmCmd, 8> arm("arm");
  tapa::stream<ap_uint<20>, kDeepFifo> pos("pos");
  tapa::stream<Meta, kDeepFifo> meta("meta");
  tapa::stream<ap_uint<12>, kDeepFifo> buf_rd("buf_rd");
  tapa::stream<ap_uint<13>, kDeepFifo> sbslot("sbslot");
  tapa::stream<ap_uint<12 + 512>, kDeepFifo> buf_wr("buf_wr");   // >= kOutCredits
  tapa::task()
      .invoke(Fetch, memq, memq_beats, mwords)
      .invoke(Fetch, compq, compq_beats, cwords)
      .invoke(Fetch, diagq, diagq_beats, dwords)
      .invoke(Sched, ev_ld, ev_st, ev_sr, ev_cp, ev_dg, load_done, store_done, exec_done, diag_done, err_m, err_c, err_d, cnt_mem, cnt_comp, cnt_diag, final_cnt)
      .invoke(MemDecode, mwords, cnt_mem, lcmd, scmd, err_m, rq_md, rs_md, pf_md, memq_beats, fact_beats, pool_group_addrs)
      .invoke(MemLoad, lcmd, fact_rd, ev_ld, mwr0, mwr1, mack0, mack1, piv_raw, load_done, pf_ld)
      .invoke(PivCalc, piv_raw, piv_data, piv_kinds, pivot_floor, pivot_mode)
      .invoke(PivRec, piv_kinds, rec_mem)
      .invoke(MemStore, scmd, fact_wr, ev_st, ev_sr, mrd0, mrd1, mresp0, mresp1, piv_data, store_done, rq_st, rs_st, pf_st)
      .invoke(CompEngine, cwords, cnt_comp, arm, pos, err_c, rq_ce, rs_ce, pf_ce, compq_beats, pool_group_addrs)
      .invoke(ArrayReq, arm, pos, trd0, trd1, srd0, srd1, buf_rd, meta, sbslot, credit, rq_ar)
      .invoke(ArrayExec, meta, sresp0, sresp1, rresp0, rresp1, bresp, tresp0, tresp1, inv, sbslot, abeat, credit, inv_end, rq_ex, rs_ex, pf_ex, tack0, tack1, bufack, ackstop, acksnap, cpmarks)
      .invoke(ArrayCompute, abeat, twr0, twr1, buf_wr, nf_exec)
      .invoke(CpTrack, cpmarks, acksnap, ackstop, ev_cp, exec_done, rs_ar, rq_cp, rs_cp, pf_cp)
      .invoke<tapa::detach>(SrcBuf, buf_wr, bufack, buf_rd, bresp)
      .invoke(DiagFront, dwords, cnt_diag, drd0, drd1, dresp0, dresp1, dblk, err_d, rq_ld, rs_ld, diagq_beats, pool_group_addrs)
      .invoke(DiagBack, dblk, dwr0, dwr1, dack0, dack1, inv, inv_end, ev_dg, rec_diag, diag_done, rq_dg, rs_dg, pf_dg, pivot_floor, pivot_mode)
      .invoke<tapa::detach>(PoolGroup0, twr0, trd0, srd0, dwr0, drd0, mwr0, mrd0, sq01, sq02, ptag0, pp0)
      .invoke<tapa::detach>(PoolRetire0, ptag0, sp01, sp02, tack0, tresp0, sresp0, rresp0, dack0, dresp0, mack0, mresp0)
      .invoke<tapa::detach>(PoolStore0_1, sq01, sp01)
      .invoke<tapa::detach>(PoolStore0_2, sq02, sp02)
      .invoke<tapa::detach>(PoolGroup1, twr1, trd1, srd1, dwr1, drd1, mwr1, mrd1, sq11, sq12, ptag1, pp1)
      .invoke<tapa::detach>(PoolRetire1, ptag1, sp11, sp12, tack1, tresp1, sresp1, rresp1, dack1, dresp1, mack1, mresp1)
      .invoke<tapa::detach>(PoolStore1_1, sq11, sp11)
      .invoke<tapa::detach>(PoolStore1_2, sq12, sp12)
      .invoke(Log, final_cnt, rec_mem, rec_diag, pp0, pp1, nf_exec, pf_md, pf_ce, pf_dg, pf_ld, pf_st, pf_ex, pf_cp, rq_lg, rs_lg, tstop, log)
      .invoke(Timer, rq_md, rs_md, rq_ce, rs_ce, rq_dg, rs_dg, rq_ld, rs_ld, rq_st, rs_st, rq_ex, rs_ex, rq_lg, rs_lg, rq_ar, rs_ar, rq_cp, rs_cp, tstop);
}
