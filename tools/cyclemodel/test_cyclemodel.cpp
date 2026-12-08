// Self-test of the cycle model on ISA_v0.1 streams: hand-derived cycle counts (initial parameters: L_rmw 12, T_diag = 40 + 30 w, HBM latency 150, fetch latency 150,
// DEC_WPC 4, dec_ahead 2, preload 1 vector/cycle, O_op = 0, no bandwidth table) for the 3x3 (SPEC 13) example, a DIAG port-conflict stream, PIVCHK and experiment J.
// Timing rules (ISA_v0.2, docs/CYCLE_MODEL.md): DIAG runs on its own unit from DIAGQ; TRSM waits DG; there is no implicit drain: APPLY_GROUP(s) waits CP >= TRSM(s);
// a TRSM / APPLY_GROUP completes (CP) L_rmw after its last write; a DIAG pool access on the group the array writes costs the array one cycle.
#undef NDEBUG
#include "../planner/test_common.h"
#include "cyclemodel.h"
int g_checks = 0;
using namespace isa; using std::vector;
static cyc::Result model(const vector<uint32_t>& m, const vector<uint32_t>& c, const vector<uint32_t>& d, uint32_t o_op = 0, uint32_t wpc = 4) {
    cyc::Params p; p.O_op_sweep = {o_op}; p.dec_wpc_sweep = {wpc}; return cyc::run(m.data(), m.size(), c.data(), c.size(), d.data(), d.size(), p, false);
}
int main() {
    // ===== (a) 3x3 example of SPEC 13: S0 (w2, R={2}, C={2}, 4 vectors) in G0, S1 (w1) in G1.
    //  MEMQ: LOAD S0, LOAD S1, STORE S0 (CP>=2), STORE S1 (CP>=3). DIAGQ: DIAG S0 (LD>=1), DIAG S1 (LD>=2, CP>=2). COMPQ: TRSM S0 (DG>=1), GROUP S0 (LD>=2), TRSM S1 (DG>=2).
    //  Every first item is fetched at 150 + 1 = 151 and decoded by 152 (DIAG S1: 5 words -> 2 decode cycles -> 154; GROUP header 6 words -> 154).
    //  MEM: LOAD S0 issue 152..156, data 306 (ld1); LOAD S1 156..157, data 307 (ld2).
    //  DIAG S0 starts 306 (waits LD), 40 + 60 = 100 -> 406 (dg1).
    //  TRSM S0 starts 406 (waits DG): the gap 0..406 = 306 MEM wait (what delayed DIAG S0) + 100 exposed diagonal unit; panels 2 -> 408; APPLY_GROUP follows: drain 12 -> 420; cp1 = 420.
    //  GROUP S0 starts 420; target S1 (vertical arm, 1 resident, 1 inflow, other group): preload 420..421, inflow 421..422, decode rule (8 words / 4 = 2 > 1 beat): +1 -> 423; cp2 = 435.
    //  DIAG S1 starts 435 (waits CP>=2), 70 -> 505. TRSM S1 starts 505 (decode done at 407): gap 423..505 = 70 exposed diagonal + 12 drain (DIAG S1 was delayed by its CP wait);
    //  no panels, no group after it: 505; cp3 = 517.
    //  STORE S0 (CP>=2 = 435) 435..439 -> response 589; STORE S1 (CP>=3 = 517) 517..518 -> 668. Total 668 = 306 + 170 + 2 + 24 + 1 + 1 + 1 + tail 163.
    {
        vector<int> ptr{0, 2, 3}; auto pat = dense_blocks(ptr, {{0,0},{1,0},{0,1},{1,1}}); Example x(ptr, pat);
        PlanInput in; in.n = 3; in.sym = &x.sym; in.plan = &x.plan; PlanOptions po; po.order_mode = 0; po.merge_alpha = -1; po.pack_btf = false; PlanArtifacts art; run_planner(in, po, &art);
        cyc::Result r = model(art.memq, art.compq, art.diagq);
        EXPECT(r.ok && r.early.size() == 1, "3x3 model runs");
        const cyc::Breakdown& b = r.early[0].b;
        EXPECT(b.total == 668, "3x3 total cycles 668");
        EXPECT(b.mem_wait == 306 && b.apply_inflow == 1 && b.preload_stall == 1 && b.factor_diag == 170 && b.factor_panel == 2 && b.drains == 24 && b.tail == 163 && b.same_group_extra == 0 && b.decode_stall == 1 && b.fetch_stall == 0 && b.o_op == 0 && b.diag_port == 0, "3x3 breakdown");
        EXPECT(r.diags == 2 && r.factors == 2 && r.groups == 1, "3x3 counts");
        // O_op = 8: LOAD S0 152..164 -> 314, LOAD S1 164..173 -> 323; DIAG S0 314..414; TRSM S0 414..424 (8 + 2), drain -> 436; GROUP 436, first arm at 444: preload 444..445, inflow 445..446, +1 decode -> 447,
        //  cp2 = 459; DIAG S1 459..529; TRSM S1 529..537 (8), cp3 = 549; STORE S1 549..558 -> 708. O_op cycles 3 x 8 = 24 on the array.
        cyc::Result r8 = model(art.memq, art.compq, art.diagq, 8);
        EXPECT(r8.ok && r8.early[0].b.total == 708 && r8.early[0].b.o_op == 24 && r8.early[0].b.mem_wait == 314, "3x3 with O_op = 8: 708 cycles");
    }
    // ===== (b) DIAG port conflict (hand-built). A (w1, R=1, C=1: 3 vectors, G0+0), B (w1: 1 vector, G0+3, target of A, same group), C (w2: 2 vectors, G0+4, independent).
    //  MEMQ: LOAD A, LOAD B, LOAD C, STORE A (CP>=2), STORE C (CP>=3), STORE B (CP>=4). DIAGQ: DIAG A (LD>=1), DIAG C (LD>=3), DIAG B (CP>=2). COMPQ: TRSM A (DG>=1), GROUP A (LD>=2), TRSM C (DG>=2), TRSM B (DG>=3).
    //  MEM: LOAD A 152..155 -> 305, LOAD B 155..156 -> 306, LOAD C 156..158 -> 308.
    //  DIAG A 305..375 (70). DIAG C: the unit is busy until 375: 375..475 (100), accesses 2 x 2 = 4 on G0 during [375, 475).
    //  TRSM A starts 375: gap 305 MEM wait + 70 diagonal; its 2 panel vectors on G0 overlap DIAG C: +4 cycles -> 381; drain 12 -> 393; cp1 = 393.
    //  GROUP A at 393 (decoded 154): arm A->B same group (no source buffer): preload 393..394, inflow 2 cycles 394..396; cp2 = 408.
    //  TRSM C (DG>=2 = 475): starts 475, gap 79 = exposed DIAG C; no panels; cp3 = 487.  DIAG B (CP>=2 = 408, unit free at 475): 475..545 (70). TRSM B: 545 (70 exposed); cp4 = 557.
    //  STORE A 408..411 -> 561; STORE C 487..489 -> 639; STORE B 557..558 -> 708. Total 708 = 305 + 219 + 2 + 12 + 1 + 1 + 1 + 4 (port) + tail 163.
    {
        vector<uint32_t> mem, comp, dq; Wait w;
        enc_mem(mem, MEM_LOAD, 1, 3, 0, 0, nullptr, 0); enc_mem(mem, MEM_LOAD, 1, 1, 1, 3, nullptr, 0); enc_mem(mem, MEM_LOAD, 2, 2, 2, 4, nullptr, 0);
        w = {CP, 2}; enc_mem(mem, MEM_STORE, 1, 3, 0, 0, &w, 1); w = {CP, 3}; enc_mem(mem, MEM_STORE, 2, 2, 2, 4, &w, 1); w = {CP, 4}; enc_mem(mem, MEM_STORE, 1, 1, 1, 3, &w, 1); mem.push_back(0);
        w = {LD, 1}; enc_diag(dq, 1, 0, 0, 1, 0, &w, 1); w = {LD, 3}; enc_diag(dq, 2, 4, 2, 2, 0, &w, 1); w = {CP, 2}; enc_diag(dq, 1, 3, 1, 1, 0, &w, 1); dq.push_back(0);
        w = {DG, 1}; enc_trsm(comp, 1, 0, 1, 1, 0, &w, 1);
        { Wait gw[2] = {{LD, 2}, {CP, 1}}; enc_group_header(comp, 1, 0, 2, 1, 1, 0, 0, gw, 2); }   // ISA_v0.2: the group waits CP >= TRSM A (no implicit drain)
        TargetRec t; t.o_col = 3; t.w_o = 1; t.o_row = 4; t.same_group = 1; t.vmask = 1; t.hmask = 1; t.vres0 = 0; t.vstream = 0; t.v_nw = 1; t.h_nw = 0; uint32_t vd[1] = {1u << 20};
        enc_target(comp, t, vd, nullptr);
        w = {DG, 2}; enc_trsm(comp, 2, 4, 0, 0, 0, &w, 1); w = {DG, 3}; enc_trsm(comp, 1, 3, 0, 0, 0, &w, 1); comp.push_back(0);
        cyc::Result r = model(mem, comp, dq); const cyc::Breakdown& b = r.early[0].b;
        EXPECT(r.ok && b.total == 708, "port-conflict stream: 708 cycles");
        EXPECT(b.diag_port == 4 && b.mem_wait == 305 && b.factor_diag == 219 && b.drains == 12 && b.same_group_extra == 1 && b.tail == 163, "port-conflict breakdown: 4 cycles lost to DIAG C on G0");
        // Q (pipelined unit for widths <= 4): DIAG C enters at 306 (one cycle after DIAG A) -> 308 (LD) .. 408: TRSM C no longer waits; strictly faster
        cyc::Params p; p.O_op_sweep = {0}; p.dec_wpc_sweep = {4}; cyc::Variant q; q.diag_pipe = true; q.pipe_max_w = 4; p.variants = {q};
        cyc::Result rq = cyc::run(mem.data(), mem.size(), comp.data(), comp.size(), dq.data(), dq.size(), p, false);
        EXPECT(rq.ok && rq.early[1].b.total < b.total && q.label() == "t0r0sb0Q4", "Q4: pipelined diagonal unit is faster here");
    }
    // ===== (b2) MEMQ head-of-line blocking: A (w1, 3 vectors), B (w1, 1 vector, target of A, same group), C (w1, 1 vector, independent).
    //  MEMQ: LOAD A, LOAD B, STORE A (CP>=2), LOAD C (no wait, but behind STORE A), STORE B (CP>=3), STORE C (CP>=4). DIAGQ: DIAG A (LD>=1), DIAG B (CP>=2), DIAG C (LD>=3).
    //  COMPQ: TRSM A (DG>=1), GROUP A (LD>=2), TRSM B (DG>=2), TRSM C (DG>=3).
    //  LOAD A 152..155 -> 305, LOAD B 155..156 -> 306. DIAG A 305..375; TRSM A 375..377, drain -> 389; GROUP A: preload 389..390, inflow 2 (same group) -> 392; cp2 = 404.
    //  STORE A 404..407 (response 557); LOAD C must wait for it (in-order issue): 407..408 -> 558. DIAG B 404..474; TRSM B 474 (cp3 486); DIAG C 558..628; TRSM C 628 (cp4 640).
    //  STORE B 486..487 -> 637; STORE C 640..641 -> 791. Total 791; MEM wait 305 + 84 (DIAG C waited for LOAD C until 558; the array was idle from 474).
    {
        vector<uint32_t> mem, comp, dq; Wait w;
        enc_mem(mem, MEM_LOAD, 1, 3, 0, 0, nullptr, 0); enc_mem(mem, MEM_LOAD, 1, 1, 1, 3, nullptr, 0);
        w = {CP, 2}; enc_mem(mem, MEM_STORE, 1, 3, 0, 0, &w, 1); enc_mem(mem, MEM_LOAD, 1, 1, 2, 4, nullptr, 0);
        w = {CP, 3}; enc_mem(mem, MEM_STORE, 1, 1, 1, 3, &w, 1); w = {CP, 4}; enc_mem(mem, MEM_STORE, 1, 1, 2, 4, &w, 1); mem.push_back(0);
        w = {LD, 1}; enc_diag(dq, 1, 0, 0, 1, 0, &w, 1); w = {CP, 2}; enc_diag(dq, 1, 3, 1, 1, 0, &w, 1); w = {LD, 3}; enc_diag(dq, 1, 4, 2, 1, 0, &w, 1); dq.push_back(0);
        w = {DG, 1}; enc_trsm(comp, 1, 0, 1, 1, 0, &w, 1); { Wait gw[2] = {{LD, 2}, {CP, 1}}; enc_group_header(comp, 1, 0, 2, 1, 1, 0, 0, gw, 2); }   // ISA_v0.2: the group waits CP >= TRSM A (no implicit drain)
        TargetRec t; t.o_col = 3; t.w_o = 1; t.o_row = 4; t.same_group = 1; t.vmask = 1; t.hmask = 1; t.v_nw = 1; uint32_t vd[1] = {1u << 20};
        enc_target(comp, t, vd, nullptr); w = {DG, 2}; enc_trsm(comp, 1, 3, 0, 0, 0, &w, 1); w = {DG, 3}; enc_trsm(comp, 1, 4, 0, 0, 0, &w, 1); comp.push_back(0);
        cyc::Result r = model(mem, comp, dq);
        EXPECT(r.ok && r.early[0].b.total == 791 && r.early[0].b.mem_wait == 389, "head-of-line blocking: LOAD C behind STORE A, 791 cycles");
    }
    // ===== (c) PIVCHK only (20 1x1 blocks): MEMQ = PIVCHK n 20, END. Decoded 152; read 80 B (2 beats) + write 80 B (2 beats): issue 152..156; read latency 150 + write latency 150 -> 456.
    {
        vector<uint32_t> mem, comp{0}, dq{0}; enc_pivchk(mem, 20, 0, 0, nullptr, 0); mem.push_back(0);
        cyc::Result r = model(mem, comp, dq);
        EXPECT(r.ok && r.pivchks == 1 && r.early[0].b.total == 456 && r.early[0].b.tail == 456, "PIVCHK: 456 cycles, all of it after the (empty) array timeline");
    }
    // ===== (d) experiment J in the stream: LOAD B reuses A's addresses and waits SR >= 1 (read-out) or ST >= 1 (write response).
    //  A, B: w1, 3 vectors at G0+0. MEMQ: LOAD A, STORE A (CP>=1), LOAD B (SR>=1 | ST>=1), END. DIAGQ: DIAG A (LD>=1), DIAG B (LD>=2). COMPQ: TRSM A (DG>=1), TRSM B (DG>=2).
    //  With SR the LOAD of B may start when A's 3 vectors are read out (STORE start + 3); with ST only when the write response is back (STORE issue end + 150): exactly 150 cycles later.
    {
        auto build = [](uint32_t counter) {
            vector<uint32_t> mem, comp, dq; Wait w;
            enc_mem(mem, MEM_LOAD, 1, 3, 0, 0, nullptr, 0); w = {CP, 1}; enc_mem(mem, MEM_STORE, 1, 3, 0, 0, &w, 1); w = {counter, 1}; enc_mem(mem, MEM_LOAD, 1, 3, 1, 0, &w, 1); mem.push_back(0);
            w = {LD, 1}; enc_diag(dq, 1, 0, 0, 1, 0, &w, 1); w = {LD, 2}; enc_diag(dq, 1, 0, 1, 1, 0, &w, 1); dq.push_back(0);
            w = {DG, 1}; enc_trsm(comp, 1, 0, 1, 1, 0, &w, 1); w = {DG, 2}; enc_trsm(comp, 1, 0, 1, 1, 0, &w, 1); comp.push_back(0);
            return std::make_tuple(mem, comp, dq);
        };
        auto [m1, c1, d1] = build(SR); auto [m2, c2, d2] = build(ST);
        cyc::Result rs = model(m1, c1, d1), rt = model(m2, c2, d2);
        EXPECT(rs.ok && rt.ok && rt.early[0].b.total - rs.early[0].b.total == 150, "J: waiting on SR saves the write latency (150 cycles) here");
        cyc::Params q; q.O_op_sweep = {0}; q.dec_wpc_sweep = {4}; q.rd_bw = {{0, 8.0}};   // 8 GB/s = 32 bytes per cycle: a 12-byte LOAD still takes n_vec = 3 cycles (pool side)
        cyc::Result r2 = cyc::run(m1.data(), m1.size(), c1.data(), c1.size(), d1.data(), d1.size(), q, false);
        EXPECT(r2.ok && r2.early[0].b.total == rs.early[0].b.total, "bandwidth table: small transfers are bound by the pool side");
    }
    // ===== (e) variants and the ring depth on planner streams ======
    {   // packed BTF example (blocks 1, 3, 2 -> pack of width 6 with largest block 3; then widths 2, 3), tdiag mode 2: P times the pack's DIAG by dw = 3 (20 + 30 = 50) instead
        // of w = 6 (80). The pack's DIAG is the first thing the array waits for, so the total drops by exactly 30.
        vector<int> ptr{0, 1, 2, 4, 6, 8, 11};
        auto pat = dense_blocks(ptr, {{0,0},{1,1},{2,2},{1,2},{2,1},{3,3},{4,4},{5,5},{4,5},{5,4}}); Example x(ptr, pat);
        PlanInput in; in.n = 11; in.sym = &x.sym; in.plan = &x.plan; in.btf_bounds = {0, 1, 4, 6, 11};
        PlanOptions po; po.order_mode = 0; po.merge_alpha = -1; PlanArtifacts art; run_planner(in, po, &art);
        cyc::Params p; p.O_op_sweep = {0}; p.dec_wpc_sweep = {4};
        cyc::Variant a; a.tdiag = 2; cyc::Variant bvar = a; bvar.pack_bd = true; p.variants = {a, bvar};
        cyc::Variant g3; g3.tdiag = 2; g3.drain = 1; g3.diag_indep = true; g3.src_buffer = 4096; g3.pack_bd = true; cyc::Variant g3q = g3; g3q.diag_pipe = true;
        p.deferred_variants = {g3, g3q}; p.prefetch_depths = {16}; p.inflight_limits = {64};
        cyc::Result r = cyc::run(art.memq.data(), art.memq.size(), art.compq.data(), art.compq.size(), art.diagq.data(), art.diagq.size(), p, true, art.target_ids.data(), art.target_ids.size());
        EXPECT(r.ok && r.early.size() == 3, "variants run");
        EXPECT(r.early[1].b.total - r.early[2].b.total == 30, "P: the pack's DIAG timed by its largest block (50 instead of 80 cycles)");
        uint64_t t3 = 0, t3q = 0; for (auto& d : r.deferred) if (d.h3) { if (d.var.diag_pipe) t3q = d.b.total; else t3 = d.b.total; }
        EXPECT(t3 && t3q && t3q <= t3, "H3 (deferred estimate) runs; pipelined diagonal unit not slower");
    }
    {   // tdiag mode 1 (20 + 10 w) on the 3x3 of (a): DIAG S0 40 instead of 100, DIAG S1 30 instead of 70; both are fully exposed: 668 - 60 - 40 = 568
        vector<int> ptr{0, 2, 3}; auto pat = dense_blocks(ptr, {{0,0},{1,0},{0,1},{1,1}}); Example x(ptr, pat);
        PlanInput in; in.n = 3; in.sym = &x.sym; in.plan = &x.plan; PlanOptions po; po.order_mode = 0; po.merge_alpha = -1; po.pack_btf = false; PlanArtifacts art; run_planner(in, po, &art);
        cyc::Params p; p.O_op_sweep = {0}; p.dec_wpc_sweep = {4}; cyc::Variant v; v.tdiag = 1; p.variants = {v};
        cyc::Result r = cyc::run(art.memq.data(), art.memq.size(), art.compq.data(), art.compq.size(), art.diagq.data(), art.diagq.size(), p, false);
        EXPECT(r.ok && r.early[1].b.total == 568 && r.early[1].b.factor_diag == 70, "tdiag 20 + 10 w: 568 cycles");
    }
    {   // source buffer on a same-group arm (A -> B in G0): with sb_en in TRSM A and GROUP A the arm streams 1 beat instead of 2 (no halving); the 8-word record still
        // needs 2 decode cycles, so the total is the same and the cycle moves from same-group extra to decode stall
        auto build = [](uint32_t sb) {
            vector<uint32_t> mem, comp, dq; Wait w;
            enc_mem(mem, MEM_LOAD, 1, 3, 0, 0, nullptr, 0); enc_mem(mem, MEM_LOAD, 1, 1, 1, 3, nullptr, 0);
            w = {CP, 2}; enc_mem(mem, MEM_STORE, 1, 3, 0, 0, &w, 1); w = {CP, 3}; enc_mem(mem, MEM_STORE, 1, 1, 1, 3, &w, 1); mem.push_back(0);
            w = {LD, 1}; enc_diag(dq, 1, 0, 0, 1, 0, &w, 1); w = {CP, 2}; enc_diag(dq, 1, 3, 1, 1, 0, &w, 1); dq.push_back(0);
            w = {DG, 1}; enc_trsm(comp, 1, 0, 1, 1, sb, &w, 1); { Wait gw[2] = {{LD, 2}, {CP, 1}}; enc_group_header(comp, 1, 0, 2, 1, 1, 0, sb, gw, 2); }
            TargetRec t; t.o_col = 3; t.w_o = 1; t.o_row = 4; t.same_group = 1; t.vmask = 1; t.hmask = 1; t.v_nw = 1; uint32_t vd[1] = {1u << 20};
            enc_target(comp, t, vd, nullptr); w = {DG, 2}; enc_trsm(comp, 1, 3, 0, 0, 0, &w, 1); comp.push_back(0);
            return std::make_tuple(mem, comp, dq);
        };
        auto [m0, c0, d0] = build(0); auto [m1, c1, d1] = build(sb_word(0, 1));
        cyc::Result r0 = model(m0, c0, d0), r1 = model(m1, c1, d1);
        EXPECT(r0.ok && r1.ok && r0.early[0].b.same_group_extra == 1 && r1.early[0].b.same_group_extra == 0 && r1.early[0].b.decode_stall == 1 && r0.early[0].b.total == r1.early[0].b.total, "source buffer (sb_en): no halving, same total, breakdown differs");
        EXPECT(r0.inflow_by_src[0] == 1 && r0.same_by_src[0] == 1 && r0.inflow_by_src[2] == 1, "inflow by source size: 1 beat, source has 3 vectors");
    }
    {   // ring depth on the 7x7 (next-fit plan): a smaller ring is never faster; the planner's streams pass the model with every R; deferred H2 properties
        vector<int> ptr{0, 2, 3, 5, 7}; auto pat = dense_blocks(ptr, {{0,0},{2,0},{3,0}, {1,1},{2,1}, {0,2},{1,2},{2,2},{3,2}, {0,3},{2,3},{3,3}}); Example x(ptr, pat);
        PlanInput in; in.n = 7; in.sym = &x.sym; in.plan = &x.plan; uint64_t prev = 0; bool mono = true;
        for (uint32_t R : {8u, 4u, 2u, 1u}) {
            PlanOptions po; po.order_mode = 0; po.merge_alpha = -1; po.ring_depth = R; PlanArtifacts art; run_planner(in, po, &art);
            cyc::Result r = model(art.memq, art.compq, art.diagq); EXPECT(r.ok, "7x7 model runs for every R");
            mono = mono && r.early[0].b.total >= prev; prev = r.early[0].b.total;
        }
        EXPECT(mono, "7x7: total non-increasing in the ring depth");
        PlanOptions po; po.order_mode = 0; po.merge_alpha = -1; PlanArtifacts art; run_planner(in, po, &art);
        cyc::Params p; p.O_op_sweep = {0}; p.dec_wpc_sweep = {4}; p.prefetch_depths = {1, 4, 16, 64}; p.inflight_limits = {16, 64};
        cyc::Result r = cyc::run(art.memq.data(), art.memq.size(), art.compq.data(), art.compq.size(), art.diagq.data(), art.diagq.size(), p, true, art.target_ids.data(), art.target_ids.size());
        EXPECT(r.ok, "H2 runs");
        auto tot = [&](uint32_t W, uint32_t N, uint32_t M) { for (auto& x2 : r.deferred) if (x2.window == W && x2.prefetch == N && x2.inflight == M) return x2.b.total; return (uint64_t)0; };
        bool mono2 = true;
        for (uint32_t W : {3u, 1u}) for (uint32_t M : {16u, 64u}) { uint64_t pv = ~0ull; for (uint32_t N : {1u, 4u, 16u, 64u}) { const uint64_t t = tot(W, N, M); mono2 = mono2 && t && t <= pv; pv = t; } }
        for (uint32_t W : {3u, 1u}) for (uint32_t N : {1u, 4u, 16u, 64u}) mono2 = mono2 && tot(W, N, 64) <= tot(W, N, 16);
        EXPECT(mono2, "H2: total non-increasing in the prefetch depth and in the in-flight limit");
    }
    {   // L_pool: L_rmw = L_exec + L_pool when L_pool is given
        cyc::Params p; std::string err; FILE* f = std::fopen("test_lpool.cfg", "w"); std::fprintf(f, "L_pool = 5\nL_exec = 7\n"); std::fclose(f);
        EXPECT(p.load("test_lpool.cfg", err) && p.L_rmw == 12, "L_exec 7 + L_pool 5 = L_rmw 12"); std::remove("test_lpool.cfg");
    }
    std::printf("ALL CHECKS PASSED (%d checks)\n", g_checks); return 0;
}
