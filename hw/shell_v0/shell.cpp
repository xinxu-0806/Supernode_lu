// shell_v0 — M0 shell (TASK_M-1 step 7): the TAPA task structure of SPEC_v0 section 6 with real interfaces and ports.
// Implemented: instruction fetch (MEMQ, COMPQ), MemEngine (LOAD / STORE with unpack / pack between 64-byte HBM beats and w-float vectors,
// several reads and writes in flight), Sched (LD / ST / CP counters), the L-shape pool (two groups of URAM, two ports per group,
// COMP before MEM), the 16 x 16 array with the fixed 16-lane adder tree (SPEC 4.1), the 4K-vector source buffer, and the log.
// The diagonal unit is a placeholder: FACTOR reads the w diagonal vectors and writes them back unchanged (no LU, no inverses, no panels).
// The array's inflow interface carries a source selector (pool / source buffer / HBM); M0 connects pool and source buffer, the HBM path is a stub.
// ISA: docs/ISA_v0.md (v0). Everything here is the shell: no performance claim, no golden-exact FACTOR.
#include <ap_int.h>
#include <cstdint>
#include <tapa.h>
#if !defined(__SYNTHESIS__) && defined(SHELL_DEBUG)
#include <cstdio>
#define DBG(...) std::fprintf(stderr, __VA_ARGS__)
#else
#define DBG(...)
#endif

using Word = ap_uint<512>;                 // one pool address = one vector of 16 FP32 = one 64-byte HBM beat
using U32 = ap_uint<32>;
using Cnt = ap_uint<96>;                   // {CP[95:64], ST[63:32], LD[31:0]}
using PoolWr = ap_uint<20 + 512>;          // {data, offset}
using ArmCmd = ap_uint<128>;
using Meta = ap_uint<64>;

constexpr unsigned kGroupAddrs = 163840;   // POOL_ADDR / 2 (SPEC 3.3 initial value: 327,680 addresses = 640 URAM)
constexpr unsigned kBanks = 5, kBankAddrs = 32768;   // a group = 5 banks x 32768 addresses (8 URAM segments of 4096 each)
constexpr unsigned kSrcBufAddrs = 4096;    // source buffer (DECISIONS 2026-11-30 item 4)
constexpr unsigned kCredits = 32;          // outstanding pool requests per client (response FIFOs are 64 deep)

// ---------------- helpers ----------------
static float lane_f(const Word& v, int k) { ap_uint<32> b = v.range(32 * k + 31, 32 * k); union { uint32_t u; float f; } x; x.u = b.to_uint(); return x.f; }
static unsigned popc16(ap_uint<16> m) {
#pragma HLS inline
  unsigned c = 0;
  for (int i = 0; i < 16; ++i) c += m[i];
  return c;
}
static void set_lane(Word& v, int k, float f) { union { uint32_t u; float f; } x; x.f = f; v.range(32 * k + 31, 32 * k) = x.u; }

// ---------------- instruction fetch: 64-byte beats -> 32-bit words ----------------
void Fetch(tapa::async_mmap<Word>& q, uint32_t beats, tapa::ostream<U32>& words) {
  uint32_t issued = 0, received = 0; Word cur = 0; int left = 0;
FETCH:
  while (received < beats || left > 0) {
#pragma HLS pipeline II = 1
    if (issued < beats && !q.read_addr.full()) { q.read_addr.write(issued); ++issued; }
    if (left > 0) {
      if (!words.full()) { words.write(cur.range(31, 0)); cur >>= 32; --left; }
    } else if (received < beats) {
      Word b; if (q.read_data.try_read(b)) { cur = b; left = 16; ++received; }
    }
  }
}

// ---------------- Sched: counters ----------------
void Sched(tapa::istream<bool>& ev_ld, tapa::istream<bool>& ev_st, tapa::istream<bool>& ev_cp, tapa::istream<bool>& mem_done, tapa::istream<bool>& comp_done,
           tapa::ostream<Cnt>& to_mem, tapa::ostream<Cnt>& to_comp, tapa::ostream<Cnt>& final_cnt) {
  uint32_t ld = 0, st = 0, cp = 0; bool dm = false, dc = false, dirty_m = true, dirty_c = true;
SCHED:
  while (!(dm && dc)) {
#pragma HLS pipeline II = 1
    bool e;
    if (ev_ld.try_read(e)) { ++ld; dirty_m = dirty_c = true; }
    if (ev_st.try_read(e)) { ++st; dirty_m = dirty_c = true; }
    if (ev_cp.try_read(e)) { ++cp; dirty_m = dirty_c = true; }
    if (!dm && mem_done.try_read(e)) dm = true;
    if (!dc && comp_done.try_read(e)) dc = true;
    const Cnt c = (Cnt(cp) << 64) | (Cnt(st) << 32) | Cnt(ld);
    if (dirty_m && !dm && to_mem.try_write(c)) dirty_m = false;
    if (dirty_c && !dc && to_comp.try_write(c)) dirty_c = false;
  }
  // each engine writes its last event before its done flag, so after both flags the events are already queued: drain them
  bool e;
  while (ev_ld.try_read(e)) ++ld;
  while (ev_st.try_read(e)) ++st;
  while (ev_cp.try_read(e)) ++cp;
  final_cnt.write((Cnt(cp) << 64) | (Cnt(st) << 32) | Cnt(ld));
}

// wait until every "counter >= value" holds (counters arrive as updates from Sched; keep the latest)
static void wait_counters(tapa::istream<Cnt>& cnt, Cnt& latest, const U32* w, int nw) {
WAIT:
  for (;;) {
    bool ok = true;
    for (int k = 0; k < 2; ++k) if (k < nw) {
      const unsigned c = w[k] >> 30; const uint32_t v = (w[k] & 0x3FFFFFFFu).to_uint();
      const uint32_t have = c == 0 ? latest.range(31, 0).to_uint() : c == 1 ? latest.range(63, 32).to_uint() : latest.range(95, 64).to_uint();
      ok = ok && have >= v;
    }
    if (ok) return;
    latest = cnt.read();
  }
}

// ---------------- MemEngine: LOAD / STORE ----------------
void MemEngine(tapa::istream<U32>& words, tapa::async_mmap<Word>& fact, tapa::istream<Cnt>& cnt, tapa::ostream<bool>& ev_ld, tapa::ostream<bool>& ev_st,
               tapa::ostream<PoolWr>& wr0, tapa::ostream<PoolWr>& wr1, tapa::istream<bool>& wack0, tapa::istream<bool>& wack1,
               tapa::ostream<ap_uint<20>>& rd0, tapa::ostream<ap_uint<20>>& rd1, tapa::istream<Word>& rresp0, tapa::istream<Word>& rresp1,
               tapa::ostream<bool>& done) {
  Cnt latest = 0;
MEMQ:
  for (;;) {
    const U32 w0 = words.read(); const unsigned op = w0 >> 28, nw = (w0 >> 26) & 3;
    U32 wt[2]; for (unsigned k = 0; k < 2; ++k) if (k < nw) wt[k] = words.read();
    if (op == 0) break;
    const U32 hbm = words.read(), pa = words.read();
    const unsigned w = (w0 >> 20) & 31; const uint32_t nvec = (w0 & 0xFFFFF).to_uint();
    const bool g1 = pa[19]; const uint32_t off = (pa & 0x7FFFF).to_uint();
    DBG("MEM %s w=%u nvec=%u hbm=%u pool=%x\n", op == 1 ? "LOAD" : "STORE", w, nvec, hbm.to_uint(), pa.to_uint());
    const uint32_t floats = nvec * w, beats = (floats + 15) / 16;
    wait_counters(cnt, latest, wt, nw);
    // lane masks: the low w lanes (32 bits each) of a vector
    Word lane_mask = 0;   // lane k (32 bits) enabled when k < w: one compare per lane, no 512-bit variable shift in front of the loops
    for (int k = 0; k < 16; ++k) {
#pragma HLS unroll
      lane_mask.range(32 * k + 31, 32 * k) = (unsigned(k) < w) ? 0xFFFFFFFFu : 0u;
    }
    if (op == 1) {   // LOAD: HBM beats -> vectors of w floats (vector k = floats [k w, k w + w)) -> pool
      ap_uint<1024> win = 0;   // floats [base, base + have) of the stream, float `base` in bits [31:0]
      uint32_t issued = 0, got = 0, vec = 0, acks = 0;
      ap_uint<6> have = 0, inflight = 0;      // floats in the window (0..32); pool writes not yet acknowledged (<= kCredits)
      ap_uint<5> s0 = 0; ap_uint<6> s0w = w;  // s0 = vec * w - base (0..15); s0w = s0 + w, kept in a register (no add in the compare path)
    LOAD:
      while (acks < nvec) {
#pragma HLS pipeline II = 1
        if (issued < beats && !fact.read_addr.full()) { fact.read_addr.write(hbm.to_uint() + issued); ++issued; }
        bool wrote = false, acked = false;
        if (vec < nvec && have >= s0w && inflight < kCredits && !(g1 ? wr1.full() : wr0.full())) {
          const ap_uint<1024> c = win >> (128 * (s0 >> 2));                // two-stage barrel shift: by 4-lane steps, then by 0-3 lanes
          const Word v = Word(c >> (32 * (s0 & 3))) & lane_mask;
          const PoolWr r = (PoolWr(v) << 20) | PoolWr(off + vec);
          if (g1) wr1.write(r); else wr0.write(r);
          ++vec; wrote = true;
          if (s0w >= 16) { win >>= 512; have -= 16; s0 = s0w - 16; } else s0 = s0w;
          s0w = s0 + w;
        }
        if (!wrote && got < beats && have <= 16) {
          Word bt; if (fact.read_data.try_read(bt)) { if (have == 0) win.range(511, 0) = bt; else win.range(1023, 512) = bt; have += 16; ++got; }
        }
        bool ak; if (g1 ? wack1.try_read(ak) : wack0.try_read(ak)) { ++acks; acked = true; }
        if (wrote && !acked) ++inflight; else if (!wrote && acked) --inflight;
      }
      ev_ld.write(true); DBG("MEM LOAD done\n");
    } else {         // STORE: pool -> vectors -> 64-byte beats -> HBM
      ap_uint<1024> win = 0; uint32_t req = 0, recv = 0, sent = 0, resp = 0;
      ap_uint<6> fill = 0, inflight = 0;       // floats in the window (0..31); pool reads not yet answered (<= kCredits)
      Word out = 0; bool pend = false;         // a completed 64-byte beat, written to HBM one iteration later (no read -> shift -> write path in one cycle)
      ap_uint<20> raddr = off;                 // pool address of the next read request
    STORE:
      while (resp < beats) {
#pragma HLS pipeline II = 1
        bool asked = false, answered = false;
        if (req < nvec && inflight < kCredits) { if (g1 ? rd1.try_write(raddr) : rd0.try_write(raddr)) { ++req; ++raddr; asked = true; } }   // raddr = off + req, kept in a register
        const bool can_out = !fact.write_addr.full() && !fact.write_data.full();
        const bool free_slot = !pend || can_out;           // the beat register is empty, or is written this iteration
        if (pend && can_out) { fact.write_addr.write(hbm.to_uint() + sent); fact.write_data.write(out); ++sent; pend = false; }
        if (free_slot) {
          if (recv < nvec) {
            Word v; if (g1 ? rresp1.try_read(v) : rresp0.try_read(v)) {
              const ap_uint<1024> c = ap_uint<1024>(v & lane_mask) << (32 * (fill & 3));   // two-stage barrel shift into place
              const ap_uint<1024> nw = win | (c << (128 * (fill >> 2)));
              const ap_uint<6> nf = fill + w; ++recv; answered = true;
              if (nf >= 16) { out = nw.range(511, 0); pend = true; win = nw >> 512; fill = nf - 16; } else { win = nw; fill = nf; }
            }
          } else if (fill > 0) { out = win.range(511, 0); pend = true; fill = 0; win = 0; }   // the last, partial beat
        }
        uint8_t n; if (fact.write_resp.try_read(n)) resp += unsigned(n) + 1;
        if (asked && !answered) ++inflight; else if (!asked && answered) --inflight;
      }
      ev_st.write(true); DBG("MEM STORE done\n");
    }
  }
  done.write(true);
}

// ---------------- pool group: URAM, two ports per cycle, COMP before MEM ----------------
// pool group: two non-template copies (a template gives TAPA an over-long HLS directory name); each has its own URAM array.
// Every client keeps at most kCredits requests outstanding and its response / acknowledgement FIFO holds 2 x kCredits, so responses never block.
// Each cycle: choose up to two eligible clients (priority: target write, target read, source read, diagonal write, diagonal read, source-buffer read,
// MEM write, MEM read; COMP before MEM), then exactly one access on port A and one on port B (true dual-port URAM). A group = 5 banks of 32768 addresses;
// a bank read has a registered URAM output (latency 3), the bank outputs are combined by an AND-OR select (only the addressed bank is non-zero).
// one pool bank: port a and port b each read or write it when their address falls in bank K
#define POOL_BANK(K, M) \
    if (ta && ba == (unsigned)(K)) { if (wa) M[oa] = da; else ra[K] = M[oa]; } \
    if (tb && bb == (unsigned)(K)) { if (wb) M[ob] = db; else rb[K] = M[ob]; }

#define POOL_GROUP(NAME) \
void NAME(tapa::istream<PoolWr>& tgt_wr, tapa::istream<ap_uint<20>>& tgt_rd, tapa::istream<ap_uint<21>>& src_rd, tapa::istream<PoolWr>& mem_wr, \
          tapa::istream<ap_uint<20>>& mem_rd, tapa::istream<ap_uint<20>>& dia_rd, tapa::istream<PoolWr>& dia_wr, tapa::istream<ap_uint<20>>& buf_rd, \
          tapa::ostream<bool>& tgt_ack, tapa::ostream<Word>& tgt_resp, tapa::ostream<Word>& src_resp, tapa::ostream<Word>& res_resp, tapa::ostream<bool>& mem_ack, \
          tapa::ostream<Word>& mem_resp, tapa::ostream<Word>& dia_resp, tapa::ostream<bool>& dia_ack, tapa::ostream<Word>& buf_resp) { \
  /* five separately named banks: a partitioned 2-D array gets partition names built from the whole signature, over NAME_MAX (TOOLCHAIN_NOTES 8) */ \
  static Word mem0[kBankAddrs], mem1[kBankAddrs], mem2[kBankAddrs], mem3[kBankAddrs], mem4[kBankAddrs]; \
  _Pragma("HLS bind_storage variable = mem0 type = ram_t2p impl = uram latency = 3") \
  _Pragma("HLS bind_storage variable = mem1 type = ram_t2p impl = uram latency = 3") \
  _Pragma("HLS bind_storage variable = mem2 type = ram_t2p impl = uram latency = 3") \
  _Pragma("HLS bind_storage variable = mem3 type = ram_t2p impl = uram latency = 3") \
  _Pragma("HLS bind_storage variable = mem4 type = ram_t2p impl = uram latency = 3") \
  for (;;) { \
    _Pragma("HLS pipeline II = 1") \
    _Pragma("HLS dependence variable = mem0 inter false") \
    _Pragma("HLS dependence variable = mem1 inter false") \
    _Pragma("HLS dependence variable = mem2 inter false") \
    _Pragma("HLS dependence variable = mem3 inter false") \
    _Pragma("HLS dependence variable = mem4 inter false") \
    /* arbitration with one-hot vectors: grant A = highest-priority eligible client (lowest index), grant B = next one; no sequential compare chain */ \
    ap_uint<8> el = 0; \
    el[0] = !tgt_wr.empty(); el[1] = !tgt_rd.empty(); el[2] = !src_rd.empty(); el[3] = !dia_wr.empty(); \
    el[4] = !dia_rd.empty(); el[5] = !buf_rd.empty(); el[6] = !mem_wr.empty(); el[7] = !mem_rd.empty(); \
    const ap_uint<8> ga = el & (ap_uint<8>(~el) + 1), rest = el & ~ga, gb = rest & (ap_uint<8>(~rest) + 1), hit = ga | gb; \
    const bool ta = ga != 0, tb = gb != 0; \
    ap_uint<19> addr[8]; Word data[8]; bool flag = false; \
    for (int c = 0; c < 8; ++c) { _Pragma("HLS unroll") addr[c] = 0; data[c] = 0; } \
    if (hit[0]) { const PoolWr w = tgt_wr.read(); addr[0] = w.range(18, 0); data[0] = w >> 20; } \
    if (hit[1]) { addr[1] = tgt_rd.read().range(18, 0); } \
    if (hit[2]) { const ap_uint<21> x = src_rd.read(); addr[2] = x.range(18, 0); flag = x[20]; } \
    if (hit[3]) { const PoolWr w = dia_wr.read(); addr[3] = w.range(18, 0); data[3] = w >> 20; } \
    if (hit[4]) { addr[4] = dia_rd.read().range(18, 0); } \
    if (hit[5]) { addr[5] = buf_rd.read().range(18, 0); } \
    if (hit[6]) { const PoolWr w = mem_wr.read(); addr[6] = w.range(18, 0); data[6] = w >> 20; } \
    if (hit[7]) { addr[7] = mem_rd.read().range(18, 0); } \
    const ap_uint<8> wmask = 0x49;   /* clients 0, 3, 6 write */ \
    const bool wa = (ga & wmask) != 0, wb = (gb & wmask) != 0; \
    ap_uint<19> aa = 0, ab = 0; Word da = 0, db = 0; \
    for (int c = 0; c < 8; ++c) { _Pragma("HLS unroll") if (ga[c]) { aa |= addr[c]; da |= data[c]; } if (gb[c]) { ab |= addr[c]; db |= data[c]; } }   /* AND-OR select */ \
    Word qa = 0, qb = 0; \
    /* staged read-out: each bank (8 cascaded URAM segments) reads with a registered output, then a 5:1 AND-OR select */ \
    const unsigned ba = aa >> 15, bb = ab >> 15; const ap_uint<15> oa = aa.range(14, 0), ob = ab.range(14, 0); \
    Word ra[kBanks] = {0, 0, 0, 0, 0}, rb[kBanks] = {0, 0, 0, 0, 0}; \
    POOL_BANK(0, mem0) POOL_BANK(1, mem1) POOL_BANK(2, mem2) POOL_BANK(3, mem3) POOL_BANK(4, mem4) \
    for (int k = 0; k < (int)kBanks; ++k) { _Pragma("HLS unroll") qa |= ra[k]; qb |= rb[k]; }   /* only the addressed bank is non-zero */ \
    Word q[8]; \
    for (int c = 0; c < 8; ++c) { _Pragma("HLS unroll") q[c] = ga[c] ? qa : qb; } \
    if (hit[0]) tgt_ack.write(true); \
    if (hit[1]) tgt_resp.write(q[1]); \
    if (hit[2] && flag) res_resp.write(q[2]); \
    if (hit[2] && !flag) src_resp.write(q[2]); \
    if (hit[3]) dia_ack.write(true); \
    if (hit[4]) dia_resp.write(q[4]); \
    if (hit[5]) buf_resp.write(q[5]); \
    if (hit[6]) mem_ack.write(true); \
    if (hit[7]) mem_resp.write(q[7]); \
  } \
}
POOL_GROUP(PoolGroup0)
POOL_GROUP(PoolGroup1)

// ---------------- CompEngine: COMPQ decode -> diagonal-unit placeholder and array arms ----------------
// ArmCmd: [19:0] resident start addr (pool, with group bit) | [35:20] mask | [40:36] w_s | [60:41] inflow start addr | [80:61] inflow length |
//         [100:81] target base addr | [105:101] w_o | [107:106] source (0 pool, 1 source buffer, 2 HBM stub) | [108] last arm of the group | [109] fill source buffer
void CompEngine(tapa::istream<U32>& words, tapa::istream<Cnt>& cnt, tapa::ostream<bool>& ev_cp, tapa::ostream<ArmCmd>& arm, tapa::ostream<ap_uint<20>>& pos,
                tapa::ostream<ap_uint<64>>& diag_cmd, tapa::istream<bool>& diag_done, tapa::istream<bool>& group_done, tapa::ostream<bool>& done) {
  Cnt latest = 0;
COMPQ:
  for (;;) {
    const U32 w0 = words.read(); const unsigned op = w0 >> 28, nw = (w0 >> 26) & 3;
    U32 wt[2]; for (unsigned k = 0; k < 2; ++k) if (k < nw) wt[k] = words.read();
    if (op == 0) break;
    const unsigned w = (w0 >> 20) & 31; const ap_uint<20> pa = w0 & 0xFFFFF;
    DBG("COMP op=%u w=%u pool=%x\n", op, w, pa.to_uint());
    if (op == 1) {   // FACTOR
      const U32 R = words.read(), C = words.read(), col0 = words.read(); (void)col0;
      wait_counters(cnt, latest, wt, nw);
      DBG("COMP FACTOR waits ok\n");
      diag_cmd.write((ap_uint<64>(R & 0xFFFFF) << 25) | (ap_uint<64>(w) << 20) | pa); diag_done.read();
      ev_cp.write(true); continue;
    }
    // APPLY_GROUP
    const U32 ncol = words.read(), nrow = words.read(), ntg = words.read(), hbm_s = words.read(); (void)hbm_s;
    wait_counters(cnt, latest, wt, nw);
    const uint32_t Rs = ncol.to_uint() - w; const bool use_buf = ncol.to_uint() + nrow.to_uint() <= kSrcBufAddrs;
    if (use_buf) {   // copy the source L-shape into the source buffer first
      ArmCmd c = 0; c.range(19, 0) = pa; c.range(80, 61) = ncol + nrow; c[109] = 1; arm.write(c);
    }
    const ap_uint<20> buf0 = 0; bool any = false;
  TARGETS:
    for (uint32_t t = 0; t < ntg.to_uint(); ++t) {
      const U32 t0 = words.read(), t1 = words.read(), t2 = words.read(), t3 = words.read(), t4 = words.read(), vn = words.read(), hn = words.read();
      const ap_uint<20> o_col = t0 & 0xFFFFF, o_row = t1 & 0xFFFFF; const unsigned wo = (t0 >> 20) & 31, vtype = t0[25], htype = t0[26];
      const ap_uint<16> vmask = t2 & 0xFFFF, hmask = t2 >> 16; const uint32_t vres0 = t3.to_uint(), vstream = t4.to_uint();
      const uint32_t vpop = popc16(vmask), hpop = popc16(hmask);
      const uint32_t vlen = Rs - vstream, hst = vres0 + vpop, hlen = nrow.to_uint() - hst;
      for (int ai = 0; ai < 2; ++ai) {
        const uint32_t nwd = (ai ? hn : vn).to_uint(); if (!nwd) continue;
        const bool last = (t + 1 == ntg.to_uint()) && (ai == 1 || hn == 0);
        const ap_uint<20> base_src = use_buf ? buf0 : pa;
        ArmCmd c = 0;
        c.range(19, 0) = ai ? ap_uint<20>(base_src + w + vstream) : ap_uint<20>(base_src + ncol + vres0);       // resident vectors
        c.range(35, 20) = ai ? hmask : vmask; c.range(40, 36) = w;
        c.range(60, 41) = ai ? ap_uint<20>(base_src + ncol + hst) : ap_uint<20>(base_src + w + vstream);        // inflow vectors
        c.range(80, 61) = ai ? hlen : vlen; c.range(100, 81) = ai ? o_row : o_col; c.range(105, 101) = wo; c.range(107, 106) = use_buf ? 1 : 0; c[108] = last;
        arm.write(c); any = true;
        const unsigned type = ai ? htype : vtype; const uint32_t len = ai ? hlen : vlen;
        uint32_t emitted = 0;
      DESC:
        for (uint32_t k = 0; k < nwd; ++k) {
          const U32 d = words.read();
          if (type == 0) { const uint32_t st = (d & 0xFFFFF).to_uint(), ln = (d >> 20).to_uint(); for (uint32_t q = 0; q < ln; ++q) { pos.write(st + q); ++emitted; } }
          else { pos.write(d & 0xFFFF); ++emitted; if (emitted < len) { pos.write(d >> 16); ++emitted; } }
        }
      }
    }
    if (!any) { ArmCmd c = 0; c[108] = 1; c.range(80, 61) = 0; arm.write(c); }   // keeps the group protocol (cannot happen with a valid stream)
    group_done.read(); ev_cp.write(true); DBG("COMP group done\n");
  }
  done.write(true);
}

// ---------------- Array: address side (requests) ----------------
// Meta per beat: [19:0] target addr | [24:20] lanes w_o | [25] last beat of the group | [26] arm start (load M from the next popcount resident responses)
//                [42:27] mask | [44:43] source of the data (0 pool g0, 1 pool g1, 2 source buffer) | [45] resident beat | [46] group end without a beat | [50:47] row of M
void ArrayReq(tapa::istream<ArmCmd>& arm, tapa::istream<ap_uint<20>>& pos, tapa::ostream<ap_uint<20>>& tgt_rd0, tapa::ostream<ap_uint<20>>& tgt_rd1,
              tapa::ostream<ap_uint<21>>& src_rd0, tapa::ostream<ap_uint<21>>& src_rd1, tapa::ostream<ap_uint<40>>& buf_rd,
              tapa::ostream<Meta>& meta, tapa::istream<bool>& credit) {
  uint32_t inflight = 0;   // meta items issued and not yet consumed by ArrayExec (bounds the outstanding pool reads)
ARMS:
  for (;;) {
    const ArmCmd c = arm.read();
    DBG("ARM fill=%d n=%u last=%d\n", (int)c[109], c.range(80, 61).to_uint(), (int)c[108]);
    if (c[109]) { buf_rd.write((ap_uint<40>(1) << 39) | (ap_uint<40>(c.range(80, 61)) << 20) | ap_uint<40>(c.range(19, 0))); continue; }   // fill, in order with the reads
    const ap_uint<20> res0 = c.range(19, 0), in0 = c.range(60, 41), tb = c.range(100, 81); const ap_uint<16> mask = c.range(35, 20);
    const uint32_t n = c.range(80, 61).to_uint(); const unsigned wo = c.range(105, 101), srcsel = c.range(107, 106); const bool last = c[108];
    const unsigned npop = popc16(mask);
    // resident vectors
    unsigned row = 0;
  RES:
    for (unsigned r = 0; r < npop;) {
#pragma HLS pipeline II = 1
      bool cr; if (credit.try_read(cr)) --inflight;
      if (inflight >= kCredits) continue;
      while (row < 16 && !mask[row]) ++row;
      Meta m = 0; m[45] = 1; m[26] = r == 0; m.range(42, 27) = mask; m.range(50, 47) = row; ++row; m.range(44, 43) = srcsel == 1 ? 2 : (unsigned)res0[19];
      if (srcsel == 1) buf_rd.write(ap_uint<40>(ap_uint<12>(res0 + r))); else if (res0[19]) src_rd1.write(ap_uint<21>(res0 + r) | (ap_uint<21>(1) << 20)); else src_rd0.write(ap_uint<21>(res0 + r) | (ap_uint<21>(1) << 20));
      meta.write(m); ++inflight; ++r;
    }
  BEATS:
    for (uint32_t t = 0; t < n;) {
#pragma HLS pipeline II = 1
      bool cr; if (credit.try_read(cr)) --inflight;
      if (inflight >= kCredits) continue;
      const ap_uint<20> ta = tb + pos.read();
      if (srcsel == 1) buf_rd.write(ap_uint<40>(ap_uint<12>(in0 + t))); else if (in0[19]) src_rd1.write(in0 + t); else src_rd0.write(in0 + t);
      if (ta[19]) tgt_rd1.write(ta); else tgt_rd0.write(ta);
      Meta m = 0; m.range(19, 0) = ta; m.range(24, 20) = wo; m[25] = last && t + 1 == n; m.range(44, 43) = srcsel == 1 ? 2 : (unsigned)in0[19]; meta.write(m); ++inflight; ++t;
    }
    if (n == 0 && last) { Meta m = 0; m[25] = 1; m[46] = 1; meta.write(m); ++inflight; }   // empty group end marker
  }
}

// ---------------- Array: data side (16 x 16 multipliers, 16 adder trees, subtract, write) ----------------
// FP32 primitives. In hardware these are the Xilinx floating-point IP (sign-preserving DAZ/FTZ, round to nearest even, canonical NaN 0x7FC00000).
// In the software simulation the same rules are applied explicitly (docs/ARITH_ORDER.md section 2), so csim results are bit-identical to the golden.
#ifndef __SYNTHESIS__
static float fl(float x) { union { float f; uint32_t u; } v; v.f = x; if ((v.u & 0x7F800000u) == 0) v.u &= 0x80000000u; else if ((v.u & 0x7FFFFFFFu) > 0x7F800000u) v.u = 0x7FC00000u; return v.f; }
static float fadd(float a, float b) { volatile float r = fl(a) + fl(b); return fl(r); }
static float fsub(float a, float b) { volatile float r = fl(a) - fl(b); return fl(r); }
static float fmul(float a, float b) { volatile float r = fl(a) * fl(b); return fl(r); }
#else
static float fadd(float a, float b) { return a + b; }
static float fsub(float a, float b) { return a - b; }
static float fmul(float a, float b) { return a * b; }
#endif
static float tree16(const float p[16]) {
#pragma HLS inline
  const float a0 = fadd(p[0], p[1]), a1 = fadd(p[2], p[3]), a2 = fadd(p[4], p[5]), a3 = fadd(p[6], p[7]), a4 = fadd(p[8], p[9]), a5 = fadd(p[10], p[11]), a6 = fadd(p[12], p[13]), a7 = fadd(p[14], p[15]);
  const float b0 = fadd(a0, a1), b1 = fadd(a2, a3), b2 = fadd(a4, a5), b3 = fadd(a6, a7);
  return fadd(fadd(b0, b1), fadd(b2, b3));
}
void ArrayExec(tapa::istream<Meta>& meta, tapa::istream<Word>& src0, tapa::istream<Word>& src1, tapa::istream<Word>& res0, tapa::istream<Word>& res1,
               tapa::istream<Word>& bufr, tapa::istream<Word>& tgt0, tapa::istream<Word>& tgt1, tapa::ostream<PoolWr>& wr0, tapa::ostream<PoolWr>& wr1,
               tapa::istream<bool>& ack0, tapa::istream<bool>& ack1, tapa::ostream<bool>& group_done, tapa::ostream<bool>& credit) {
  float M[16][16];
#pragma HLS array_partition variable = M complete dim = 0
  for (int x = 0; x < 16; ++x) for (int k = 0; k < 16; ++k) M[x][k] = 0.0f;
  uint32_t pending = 0; bool ending = false;
EXEC:
  for (;;) {
#pragma HLS pipeline II = 1
#pragma HLS dependence variable = M inter false
    // one step per cycle, never blocking: write acknowledgements, the end-of-group wait, or one meta item whose data is all available
    bool a0 = false, a1 = false; bool ak;
    if (ack0.try_read(ak)) a0 = true;
    if (ack1.try_read(ak)) a1 = true;
    pending -= (uint32_t)a0 + (uint32_t)a1;
    if (ending) { if (pending == 0 && group_done.try_write(true)) ending = false; continue; }
    if (meta.empty()) continue;
    const Meta m = meta.peek(nullptr);
    const unsigned sel = m.range(44, 43);
    if (m[46]) { meta.read(); credit.write(true); ending = true; continue; }
    if (m[45]) {   // resident vector -> row m[50:47] of M (the first one of an arm clears M)
      const bool avail = sel == 2 ? !bufr.empty() : sel == 1 ? !res1.empty() : !res0.empty();
      if (!avail) continue;
      meta.read(); credit.write(true);
      const Word v = sel == 2 ? bufr.read() : sel == 1 ? res1.read() : res0.read();
      const unsigned row = m.range(50, 47);
      for (int x = 0; x < 16; ++x)
        for (int k = 0; k < 16; ++k) {
#pragma HLS unroll
          const float old = m[26] ? 0.0f : M[x][k];
          M[x][k] = (x == (int)row) ? lane_f(v, k) : old;
        }
      continue;
    }
    const ap_uint<20> ta = m.range(19, 0); const unsigned wo = m.range(24, 20);
    const bool in_ok = sel == 2 ? !bufr.empty() : sel == 1 ? !src1.empty() : !src0.empty();
    const bool tg_ok = ta[19] ? !tgt1.empty() : !tgt0.empty();
    if (!(in_ok && tg_ok)) continue;
    meta.read(); credit.write(true);
    const Word in = sel == 2 ? bufr.read() : sel == 1 ? src1.read() : src0.read();
    const Word cur = ta[19] ? tgt1.read() : tgt0.read();
    Word out = cur;
    for (int x = 0; x < 16; ++x) {
#pragma HLS unroll
      float p[16];
      for (int k = 0; k < 16; ++k) p[k] = fmul(M[x][k], lane_f(in, k));
      const float t = tree16(p);
      if (x < (int)wo) set_lane(out, x, fsub(lane_f(cur, x), t));
    }
    const PoolWr wv = (PoolWr(out) << 20) | PoolWr(ta.range(18, 0));
    if (ta[19]) wr1.write(wv); else wr0.write(wv);
    ++pending;
    if (m[25]) ending = true;
  }
}

// one ordered command stream: [39] = 1: fill (copy [32:20] vectors from pool address [19:0]); [39] = 0: read buffer index [11:0]
void SrcBuf(tapa::istream<ap_uint<40>>& cmd, tapa::ostream<Word>& resp, tapa::ostream<ap_uint<20>>& prd0, tapa::ostream<ap_uint<20>>& prd1,
            tapa::istream<Word>& presp0, tapa::istream<Word>& presp1) {
  static Word buf[kSrcBufAddrs];
#pragma HLS bind_storage variable = buf type = ram_t2p impl = uram
SRCBUF:
  for (;;) {
    const ap_uint<40> c = cmd.read();
    if (!c[39]) { resp.write(buf[c.range(11, 0)]); continue; }
    const ap_uint<20> a0 = c.range(19, 0); const uint32_t n = c.range(32, 20).to_uint();
    uint32_t req = 0, got = 0;
  FILL:
    while (got < n) {
#pragma HLS pipeline II = 1
      if (req < n && req - got < kCredits) { if (a0[19] ? prd1.try_write(ap_uint<20>(a0 + req).range(18, 0)) : prd0.try_write(ap_uint<20>(a0 + req).range(18, 0))) ++req; }
      Word v; if (a0[19] ? presp1.try_read(v) : presp0.try_read(v)) { buf[got] = v; ++got; }
    }
  }
}

// ---------------- diagonal-unit placeholder ----------------
void DiagStub(tapa::istream<ap_uint<64>>& cmd, tapa::ostream<bool>& done, tapa::ostream<ap_uint<20>>& rd0, tapa::ostream<ap_uint<20>>& rd1,
              tapa::istream<Word>& resp0, tapa::istream<Word>& resp1, tapa::ostream<PoolWr>& wr0, tapa::ostream<PoolWr>& wr1, tapa::istream<bool>& ack0, tapa::istream<bool>& ack1) {
DIAG:
  for (;;) {
    const ap_uint<64> c = cmd.read(); const ap_uint<20> pa = c.range(19, 0); const unsigned w = c.range(24, 20); const bool g1 = pa[19];
    for (unsigned i = 0; i < w; ++i) {   // read the diagonal rows and write them back unchanged (placeholder for LU + inverses)
      const ap_uint<20> a = pa.range(18, 0) + i;
      if (g1) rd1.write(a); else rd0.write(a);
      const Word v = g1 ? resp1.read() : resp0.read();
      if (g1) wr1.write((PoolWr(v) << 20) | PoolWr(a)); else wr0.write((PoolWr(v) << 20) | PoolWr(a));
      if (g1) ack1.read(); else ack0.read();
    }
    done.write(true);
  }
}

// ---------------- log ----------------
void Log(tapa::istream<Cnt>& final_cnt, tapa::mmap<Word> log) {
  const Cnt c = final_cnt.read(); Word h = 0;
  h.range(31, 0) = 1;                                   // status bit0: done
  h.range(127, 96) = c.range(31, 0); h.range(159, 128) = c.range(63, 32); h.range(191, 160) = c.range(95, 64);   // header words 3, 4, 5: final LD, ST, CP
  h.range(223, 192) = 0xFFFFFFFFu; h.range(255, 224) = 0xFFFFFFFFu;                                               // words 6, 7: no error
  log[0] = h;
}

// ---------------- top ----------------
void Shell(tapa::mmap<Word> fact, tapa::mmap<Word> memq, tapa::mmap<Word> compq, tapa::mmap<Word> log, uint32_t memq_beats, uint32_t compq_beats) {
  tapa::stream<U32, 32> mwords("mwords"), cwords("cwords");
  tapa::stream<bool, 4> ev_ld("ev_ld"), ev_st("ev_st"), ev_cp("ev_cp"), mem_done("mem_done"), comp_done("comp_done");
  tapa::stream<Cnt, 2> cnt_mem("cnt_mem"), cnt_comp("cnt_comp"), final_cnt("final_cnt");
  tapa::stream<PoolWr, 8> mwr0("mwr0"), mwr1("mwr1"), twr0("twr0"), twr1("twr1"), dwr0("dwr0"), dwr1("dwr1");
  tapa::stream<bool, 64> mack0("mack0"), mack1("mack1"), tack0("tack0"), tack1("tack1"), dack0("dack0"), dack1("dack1");
  tapa::stream<ap_uint<20>, 8> mrd0("mrd0"), mrd1("mrd1"), trd0("trd0"), trd1("trd1"), drd0("drd0"), drd1("drd1"), bprd0("bprd0"), bprd1("bprd1");
  tapa::stream<ap_uint<21>, 8> srd0("srd0"), srd1("srd1");
  tapa::stream<Word, 64> mresp0("mresp0"), mresp1("mresp1"), tresp0("tresp0"), tresp1("tresp1"), sresp0("sresp0"), sresp1("sresp1"), rresp0("rresp0"), rresp1("rresp1"),
                        dresp0("dresp0"), dresp1("dresp1"), bresp("bresp");
  tapa::stream<bool, 64> credit("credit");
  tapa::stream<ArmCmd, 4> arm("arm");
  tapa::stream<ap_uint<20>, 64> pos("pos");
  tapa::stream<Meta, 64> meta("meta");
  tapa::stream<ap_uint<40>, 8> buf_rd("buf_rd");
  tapa::stream<ap_uint<64>, 2> diag_cmd("diag_cmd");
  tapa::stream<bool, 2> diag_done("diag_done"), group_done("group_done");
  // the source buffer has its own read client on each pool group (fills happen between groups)
  tapa::stream<Word, 64> bpresp0("bpresp0"), bpresp1("bpresp1");
  tapa::task()
      .invoke(Fetch, memq, memq_beats, mwords)
      .invoke(Fetch, compq, compq_beats, cwords)
      .invoke(Sched, ev_ld, ev_st, ev_cp, mem_done, comp_done, cnt_mem, cnt_comp, final_cnt)
      .invoke(MemEngine, mwords, fact, cnt_mem, ev_ld, ev_st, mwr0, mwr1, mack0, mack1, mrd0, mrd1, mresp0, mresp1, mem_done)
      .invoke(CompEngine, cwords, cnt_comp, ev_cp, arm, pos, diag_cmd, diag_done, group_done, comp_done)
      .invoke<tapa::detach>(ArrayReq, arm, pos, trd0, trd1, srd0, srd1, buf_rd, meta, credit)
      .invoke<tapa::detach>(ArrayExec, meta, sresp0, sresp1, rresp0, rresp1, bresp, tresp0, tresp1, twr0, twr1, tack0, tack1, group_done, credit)
      .invoke<tapa::detach>(SrcBuf, buf_rd, bresp, bprd0, bprd1, bpresp0, bpresp1)
      .invoke<tapa::detach>(DiagStub, diag_cmd, diag_done, drd0, drd1, dresp0, dresp1, dwr0, dwr1, dack0, dack1)
      .invoke<tapa::detach>(PoolGroup0, twr0, trd0, srd0, mwr0, mrd0, drd0, dwr0, bprd0, tack0, tresp0, sresp0, rresp0, mack0, mresp0, dresp0, dack0, bpresp0)
      .invoke<tapa::detach>(PoolGroup1, twr1, trd1, srd1, mwr1, mrd1, drd1, dwr1, bprd1, tack1, tresp1, sresp1, rresp1, mack1, mresp1, dresp1, dack1, bpresp1)
      .invoke(Log, final_cnt, log);
}
