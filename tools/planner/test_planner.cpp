// Self-test for the planner and the static checker. Every expected number is derived by hand in the comments.
#undef NDEBUG
#include "test_common.h"
#include "static_check.h"
#include <cstring>
#include <sys/stat.h>

int g_checks = 0;
using namespace isa;
using std::vector;

static float fact_at(const PlanArtifacts& a, size_t byte) { float f; std::memcpy(&f, &a.fact[byte], 4); return f; }
static vector<uint32_t> take(const vector<uint32_t>& v, size_t b, size_t n) { return vector<uint32_t>(v.begin() + b, v.begin() + b + n); }

int main() {
    // ============ 7x7 (DESIGN_v0 section 5 corrected): widths 2,1,2,2; block columns S0 {0,2,3}, S1 {1,2}, S2 {0,1,2,3}, S3 {0,2,3}; blocks full ============
    // Lists: R_0 = C_0 = {3,4,5,6}; R_1 = C_1 = {3,4}; R_2 = C_2 = {5,6}; S3: none.  n_vec = 10, 5, 6, 2.
    // FACT: bytes 80, 20, 48, 16 -> units 2, 1, 1, 1 -> offsets 0, 2, 3, 4; 5 units = 320 bytes.
    // COMP ordinals: F(S0)=1 G(S0)=2 F(S1)=3 G(S1)=4 F(S2)=5 G(S2)=6 F(S3)=7 (S3 has no target); N = 7.
    // First use: S0 1; S1 3 (nobody updates S1); S2 2 (updated by S0's group); S3 2.  Last use: S0 2, S1 4, S2 6, S3 7.
    // Load order by (first use, shape): S0, S2, S3, S1 (load ordinals 1..4).  Store order by last use: S0, S1, S2, S3.
    // Pool (planner rules: group with fewer same-group inflow beats against resident partners, tie -> G0, first fit, space reusable when the last use < first use):
    //   S0: no partner -> G0 offset 0 (10 addresses).  S2: partner S0 in G0 (beats of S0->S2 = 4 + 2 = 6) -> G1 offset 0 (6).
    //   S3: partners S0 (G0, beats S0->S3 = 2) and S2 (G1, beats S2->S3 = 2): tie -> G0, first fit offset 10 (2 addresses).
    //   S1 (first use 3): S0's last use 2 < 3, so S0's range [0,10) is free again; partner S2 in G1 (beats 2) -> G0, offset 0 (5 addresses); its LOAD waits ST >= 1 (S0's STORE).
    // ISA_v0.1: COMP ordinals T(S0)=1 G(S0)=2 T(S1)=3 G(S1)=4 T(S2)=5 G(S2)=6 T(S3)=7 (TRSM replaces FACTOR); DIAG k is the k-th DIAGQ instruction.
    // Wait words: [31:29] counter (LD 0, ST 1, CP 2, DG 3, SR 4), [28:0] value: CP>=v = 0x40000000|v, DG>=v = 0x60000000|v, SR>=v = 0x80000000|v.
    // MEMQ: LOAD S0 (3) LOAD S2 (3) LOAD S3 (3) STORE S0 CP>=2 (4) LOAD S1 SR>=1 (4: reuses S0's range, waits for its read-out) STORE S1 CP>=4 (4) STORE S2 CP>=6 (4)
    //   STORE S3 CP>=7 (4) END (1) = 30 words = 120 bytes, padded 128.
    // COMPQ (ISA_v0.2: TRSM and APPLY_GROUP carry a source-buffer word; every APPLY_GROUP(s) waits CP >= TRSM(s) because there is no implicit drain):
    //   source buffer, ring allocation from slot 0: S0 panels 8 -> sb_off 0, S1 4 -> 8, S2 4 -> 12 (sb word 0x1000 | off); S3 has no group -> sb word 0.
    //   TRSM S0 DG>=1 (5) | GROUP S0 LD>=3 CP>=1 (8 + target S2 9 + target S3 8 = 25) | TRSM S1 DG>=2 (5) | GROUP S1 LD>=4 CP>=3 (8 + 8 = 16)
    //   | TRSM S2 DG>=3 (5; its reads of S2's panels, last written by G(S1) = 4, are covered through DG>=3 -> DIAG S2's CP>=4) | GROUP S2 CP>=5 (LD>=3 already waited: 7 + 8 = 15)
    //   | TRSM S3 DG>=4 (5) | END (1) = 77 words = 308 B, padded 320. header bytes 4*(4*5 + 8 + 8 + 7) = 172, sub-heads 112, descriptors 20; END and padding 16.
    // DIAGQ (R = 8, no ring wait yet): last update of S2 = G(S1) = 4, of S3 = G(S2) = 6. DIAG S0 LD>=1 | DIAG S1 LD>=4 | DIAG S2 CP>=4 (LD>=2 dropped: 4 already waited)
    //   | DIAG S3 CP>=6 | END; each DIAG 4 words (word0, wait, col0, dw | packed << 5) = 17 words, padded 32 = 128 B.
    //   R = 1: DIAG t also waits CP >= TRSM(t-1): DIAG S1 LD>=4, CP>=1 (5 words); DIAG S2 CP >= max(4, 3) = 4; DIAG S3 CP >= max(6, 5) = 6.
    // Targets: S0->S2 same_group 0 (G0 -> G1), S0->S3 same_group 1 (G0, G0), S1->S2 0, S2->S3 0 (G1 -> G0).  Beats: 6 + 2 + 2 + 2 = 12, same-group 2.
    // Address peak: after S3 is placed 10 + 6 + 2 = 18; after S1 13.  Counters LD 4, ST 4, SR 4, CP 7 (4 TRSM + 3 groups), DG 4.
    {
        vector<int> ptr{0, 2, 3, 5, 7};
        Example x(ptr, dense_blocks(ptr, {{0,0},{2,0},{3,0}, {1,1},{2,1}, {0,2},{1,2},{2,2},{3,2}, {0,3},{2,3},{3,3}}));
        vector<Entry> ent; for (auto e : dense_blocks(ptr, {{0,0},{2,0},{3,0}, {1,1},{2,1}, {0,2},{1,2},{2,2},{3,2}, {0,3},{2,3},{3,3}})) ent.push_back({uint32_t(e.first), uint32_t(e.second), float(100 * e.first + e.second + 1)});
        PlanInput in; in.n = 7; in.sym = &x.sym; in.plan = &x.plan; in.entries = &ent;
        PlanOptions opt; opt.order_mode = 0; opt.merge_alpha = -1; opt.alloc_policy = PlanOptions::FIRST_FIT; PlanArtifacts art;
        PlanReport r = run_planner(in, opt, &art);
        EXPECT(r.supernodes == 4 && r.factors_before == 4 && r.factors_after == 4 && r.packs == 0, "7x7 shapes");
        EXPECT(r.groups == 3 && r.targets == 4 && r.arms_v == 4 && r.arms_h == 1 && r.comps == 7, "7x7 groups targets arms comps");
        EXPECT(art.fact_off == vector<uint32_t>({0, 2, 3, 4}) && r.fact_bytes == 320, "7x7 FACT offsets");
        EXPECT(art.pool_addr[0] == 0x00000 && art.pool_addr[1] == 0x00000 && art.pool_addr[2] == 0x80000 && art.pool_addr[3] == 0x0000a, "7x7 pool allocation");
        EXPECT(r.pool_fit && !r.virtual_pool && r.peak_addresses == 18, "7x7 peak addresses");
        EXPECT(art.ldord == vector<uint32_t>({1, 4, 2, 3}) && art.stord == vector<uint32_t>({1, 2, 3, 4}), "7x7 load and store ordinals");
        EXPECT(art.memq.size() == 32 && r.mem_bytes == 128, "7x7 MEMQ size");
        const uint32_t memq_hand[30] = {
            0x1020000a, 0x00000000, 0x00000000,        // LOAD S0 w2 n10 hbm 0 pool 0
            0x10200006, 0x00000003, 0x00080000,        // LOAD S2 w2 n6 hbm 3 pool G1+0
            0x10200002, 0x00000004, 0x0000000a,        // LOAD S3 w2 n2 hbm 4 pool G0+10
            0x2420000a, 0x40000002, 0x00000000, 0x00000000,   // STORE S0, wait CP>=2
            0x14100005, 0x80000001, 0x00000002, 0x00000000,   // LOAD S1 w1 n5, wait SR>=1, hbm 2, pool 0
            0x24100005, 0x40000004, 0x00000002, 0x00000000,   // STORE S1 CP>=4
            0x24200006, 0x40000006, 0x00000003, 0x00080000,   // STORE S2 CP>=6
            0x24200002, 0x40000007, 0x00000004, 0x0000000a,   // STORE S3 CP>=7
            0x00000000};                                      // END
        EXPECT(std::memcmp(art.memq.data(), memq_hand, sizeof memq_hand) == 0, "7x7 MEMQ bytes equal the hand-derived words");
        for (size_t i = 30; i < 32; ++i) EXPECT(art.memq[i] == 0, "7x7 MEMQ padding");
        EXPECT(art.compq.size() == 80 && r.comp_bytes == 320, "7x7 COMPQ size");
        EXPECT(r.comp_hdr_bytes == 172 && r.comp_sub_bytes == 112 && r.comp_desc_bytes == 20 && r.comp_pad_bytes == 16, "7x7 COMPQ byte split");
        // TRSM S0: op3 nwait1 w2 pool0 | DG>=1 | R=4 C=4 | sb_off 0, sb_en
        EXPECT(take(art.compq, 0, 5) == vector<uint32_t>({0x34200000, 0x60000001, 4, 4, 0x1000}), "7x7 TRSM S0");
        // GROUP S0: op2 nwait2 w2 pool0 | LD>=3 CP>=1 | n_col_vec 6, n_row_vec 4, targets 2, hbm_s 0 | sb 0x1000
        EXPECT(take(art.compq, 5, 8) == vector<uint32_t>({0x28200000, 0x00000003, 0x40000001, 6, 4, 2, 0, 0x1000}) , "7x7 GROUP S0 header");
        // target S0->S2: o_col G1+0, w2, types 0, same_group 0; o_row = G1+0+2+2 ; masks 3|3<<16; vres0 0; vstream 0; v_nw 1; h_nw 1; v seg (0,4); h seg (0,2)
        EXPECT(take(art.compq, 13, 9) == vector<uint32_t>({0x00280000, 0x00080004, 0x00030003, 0, 0, 1, 1, 0x00400000, 0x00200000}), "7x7 target S0->S2");
        // target S0->S3: o_col G0+10, w2, same_group 1 (bit 27); o_row = 10+2+0 = 12; masks; vres0 2; vstream 2; v_nw 1; h_nw 0; v seg (0,2)
        EXPECT(take(art.compq, 22, 8) == vector<uint32_t>({0x0820000a, 0x0000000c, 0x00030003, 2, 2, 1, 0, 0x00200000}), "7x7 target S0->S3");
        // TRSM S1: DG>=2; R=2 C=2; sb_off 8
        EXPECT(take(art.compq, 30, 5) == vector<uint32_t>({0x34100000, 0x60000002, 2, 2, 0x1008}), "7x7 TRSM S1");
        // GROUP S1: LD>=4 CP>=3; n_col 3, n_row 2, targets 1, hbm 2, sb 0x1008; target S2: o_col G1+0, o_row G1+4, masks 3|3<<16, vres0 0, vstream 0, v_nw 1, h_nw 0, seg (0,2)
        EXPECT(take(art.compq, 35, 16) == vector<uint32_t>({0x28100000, 4, 0x40000003, 3, 2, 1, 2, 0x1008,   0x00280000, 0x00080004, 0x00030003, 0, 0, 1, 0, 0x00200000}), "7x7 GROUP S1 and its target");
        // TRSM S2: op3 nwait1 w2 pool G1+0 | DG>=3 | R=2 C=2 | sb_off 12
        EXPECT(take(art.compq, 51, 5) == vector<uint32_t>({0x34280000, 0x60000003, 2, 2, 0x100c}), "7x7 TRSM S2");
        // GROUP S2: CP>=5; n_col 4, n_row 2, targets 1, hbm 3, sb 0x100c; target S3: o_col G0+10, same_group 0, o_row 12, vres0 0, vstream 0
        EXPECT(take(art.compq, 56, 15) == vector<uint32_t>({0x24280000, 0x40000005, 4, 2, 1, 3, 0x100c,   0x0020000a, 0x0000000c, 0x00030003, 0, 0, 1, 0, 0x00200000}), "7x7 GROUP S2 and its target");
        EXPECT(take(art.compq, 71, 6) == vector<uint32_t>({0x3420000a, 0x60000004, 0, 0, 0, 0}), "7x7 TRSM S3 (no group: source buffer off) + END word");
        EXPECT(r.cp_waits_comp == 3 && r.sb_enabled == 3, "7x7: three CP waits (one per group), three TRSMs with the source buffer");
        // DIAGQ: op1 nwait w pool | waits | col0 | dw (packed 0)
        const uint32_t diagq_hand[17] = {0x14200000, 0x00000001, 0, 2,     // DIAG S0 LD>=1, col0 0, dw 2
                                         0x14100000, 0x00000004, 2, 1,     // DIAG S1 LD>=4, col0 2, dw 1
                                         0x14280000, 0x40000004, 3, 2,     // DIAG S2 CP>=4 (G(S1)), col0 3
                                         0x1420000a, 0x40000006, 5, 2,     // DIAG S3 CP>=6 (G(S2)), col0 5
                                         0};
        EXPECT(art.diagq.size() == 32 && r.diag_bytes == 128 && std::memcmp(art.diagq.data(), diagq_hand, sizeof diagq_hand) == 0, "7x7 DIAGQ words (R = 8)");
        {   // INV_RING_DEPTH 1: the ring wait shows up on DIAG S1 only (CP >= TRSM S0 = 1); S2, S3 already wait for larger CP values
            PlanOptions o1 = opt; o1.ring_depth = 1; PlanArtifacts a1; PlanReport r1 = run_planner(in, o1, &a1);
            const uint32_t d1[18] = {0x14200000, 1, 0, 2,   0x18100000, 0x00000004, 0x40000001, 2, 1,   0x14280000, 0x40000004, 3, 2,   0x1420000a, 0x40000006, 5, 2,   0};
            EXPECT(r1.static_ok && std::memcmp(a1.diagq.data(), d1, sizeof d1) == 0, "7x7 DIAGQ words with R = 1: DIAG S1 waits LD>=4, CP>=1");
            EXPECT(a1.memq == art.memq && a1.compq == art.compq, "R changes only DIAGQ");
        }
        EXPECT(r.static_ok && !r.deadlock && r.static_violations == 0, "7x7 static check passes");
        EXPECT(r.final_ld == 4 && r.final_st == 4 && r.final_cp == 7 && r.final_dg == 4 && r.final_sr == 4, "7x7 final counters");
        EXPECT(r.same_group_beats == 2 && r.total_beats == 12, "7x7 same-group beats");
        EXPECT(r.fits_7_5 && r.total_bytes == 320 + 128 + 320 + 128, "7x7 total bytes (FACT, MEMQ, COMPQ, DIAGQ)");
        {   // the static checker itself: each corruption of the correct streams must be reported
            StaticCheckOptions so; so.group_addrs = 163840; so.fact_units = 5;
            auto chk = [&](vector<uint32_t> m, vector<uint32_t> c, vector<uint32_t> d, uint32_t ring = 8) { so.ring_depth = ring; return static_check(m.data(), 30, c.data(), 77, d.data(), d.size(), so); };
            EXPECT(chk(art.memq, art.compq, art.diagq).ok, "static check accepts the 7x7 streams");
            auto c1 = art.compq; c1[22] ^= 1u << 27; EXPECT(!chk(art.memq, c1, art.diagq).ok, "static check: flipped same_group bit");
            auto c2 = art.compq; c2[1] = 0x60000009; EXPECT(chk(art.memq, c2, art.diagq).deadlock, "static check: TRSM S0 waiting for DG >= 9 is a deadlock");
            auto c3 = art.compq; c3[0] |= 1u << 25; EXPECT(!chk(art.memq, c3, art.diagq).ok, "static check: non-zero reserved bit");
            auto c4 = art.compq; c4[20] = 0x00300000; EXPECT(!chk(art.memq, c4, art.diagq).ok, "static check: segment length does not add up");
            auto c5 = art.compq; c5[0] = 0x14200000; EXPECT(!chk(art.memq, c5, art.diagq).ok, "static check: COMPQ opcode 0x1 (v0 FACTOR) is illegal in v0.1");
            auto c6 = art.compq; c6[1] = 0xA0000001; EXPECT(!chk(art.memq, c6, art.diagq).ok, "static check: reserved counter id 5");
            // ISA_v0.2 coverage (negatives): GROUP S1 waiting CP >= 2 instead of 3 reads S1's panels (source buffer) written by TRSM S1 = 3 without a covering wait;
            // GROUP S2 waiting CP >= 4 instead of 5 likewise (TRSM S2 = 5); GROUP S1 pointing at S0's source-buffer slots (sb_off 0) reads another shape's vectors.
            auto n1 = art.compq; n1[37] = 0x40000002; StaticCheckResult u1 = chk(art.memq, n1, art.diagq);
            EXPECT(!u1.ok && !u1.deadlock && u1.uncovered_reads > 0, "static check: an APPLY_GROUP whose CP wait does not reach its TRSM is reported (uncovered read)");
            auto n2 = art.compq; n2[57] = 0x40000004; EXPECT(chk(art.memq, n2, art.diagq).uncovered_reads > 0, "static check: GROUP S2 with CP >= 4 instead of 5");
            auto n4 = n1; n4[42] = 0; n4[34] = 0;   // the same with the source buffer off (TRSM S1 and GROUP S1): the uncovered read is a pool read
            StaticCheckResult u4 = chk(art.memq, n4, art.diagq); EXPECT(!u4.ok && u4.uncovered_reads > 0 && !u4.messages.empty() && u4.messages[0].find("reads vector") != std::string::npos, "static check: uncovered pool read (source buffer off)");
            auto n3 = art.compq; n3[42] = 0x1000; EXPECT(chk(art.memq, n3, art.diagq).uncovered_reads > 0, "static check: source-buffer slots of another shape");
            EXPECT(chk(art.memq, art.compq, art.diagq).uncovered_reads == 0, "static check: the planner's streams have no uncovered read");
            auto m2 = art.memq; m2[11] = 0x00000003; EXPECT(!chk(m2, art.compq, art.diagq).ok, "static check: STORE with a wrong pool address");
            // FACT overwritten in place: nothing may be read after it was written in the same run
            auto raw = [&](vector<uint32_t> m) { so.ring_depth = 8; so.fact_units = 0; StaticCheckResult r = static_check(m.data(), m.size(), art.compq.data(), 77, art.diagq.data(), art.diagq.size(), so); so.fact_units = 5; return r; };
            EXPECT(raw(art.memq).fact_reads_after_write == 0, "static check: the 7x7 MEMQ reads no FACT unit after writing it");
            vector<uint32_t> r1(art.memq.begin(), art.memq.begin() + 29); r1.insert(r1.end(), {0x10200002, 4, 0xa, 0});   // LOAD S3 again after STORE S3 (END at word 29)
            vector<uint32_t> r2(art.memq.begin(), art.memq.begin() + 29); r2.insert(r2.end(), {0x30000010, 4, 7, 0});      // PIVCHK over S3's units after STORE S3
            EXPECT(raw(r2).fact_reads_after_write == 1, "static check: PIVCHK of FACT units a STORE wrote earlier in the run");
            vector<uint32_t> r3(art.memq.begin(), art.memq.begin() + 29); r3.insert(r3.end(), {0x30000010, 5, 7, 0x30000010, 5, 7, 0});   // the same segment twice
            StaticCheckResult q3 = raw(r3); EXPECT(q3.fact_reads_after_write == 1, "static check: a PIVCHK reads only before its own write; a second PIVCHK of the segment is reported");
            // DIAG S2 without its CP wait runs before the updates of S2 (G(S0), G(S1)) in the eager abstract execution
            vector<uint32_t> d2 = {0x14200000, 1, 0, 2,  0x14100000, 4, 2, 1,  0x10280000, 3, 2,  0x1420000a, 0x40000006, 5, 2,  0};
            EXPECT(!chk(art.memq, art.compq, d2).ok, "static check: DIAG S2 before the updates of S2 (missing CP wait)");
            // pairing: DIAG S3 names S2's pool address
            vector<uint32_t> d3 = art.diagq; d3[12] = 0x14280000; EXPECT(chk(art.memq, art.compq, d3).pairing, "static check: DIAG 4 and TRSM 4 name different shapes");
            // negative 1 of ISA_v0.1 (three-queue deadlock): DIAG S0 waits CP >= 1 while TRSM S0 waits DG >= 1
            vector<uint32_t> d4 = {0x18200000, 1, 0x40000001, 0, 2,  0x14100000, 4, 2, 1,  0x14280000, 0x40000004, 3, 2,  0x1420000a, 0x40000006, 5, 2,  0};
            StaticCheckResult dl = chk(art.memq, art.compq, d4);
            EXPECT(dl.deadlock && dl.deadlock_detail.find("COMPQ stuck at word 0 waiting DG>=1") != std::string::npos && dl.deadlock_detail.find("DIAGQ stuck at word 0 waiting CP>=1") != std::string::npos, "static check: three-queue deadlock with both waits named");
        }
        // FACT image: value of entry (i,j) = 100 i + j + 1 at the byte derived by hand
        EXPECT(art.fact.size() == 320 && r.scatter_missing == 0, "7x7 FACT size");
        EXPECT(fact_at(art, 32) == 501.0f, "7x7 FACT L(5,0): S0 vector 2+2, element 0 -> byte 32");
        EXPECT(fact_at(art, 64) == 6.0f, "7x7 FACT U(0,5): S0 vector 2+4+2 = 8, element 0 -> byte 64");
        EXPECT(fact_at(art, 144) == 205.0f, "7x7 FACT U(2,4): S1 unit 2, vector 1+2+1 = 4 -> byte 128+16");
        EXPECT(fact_at(art, 136) == 403.0f, "7x7 FACT L(4,2): S1 vector 1+1 = 2 -> byte 136");
        EXPECT(fact_at(art, 264) == 606.0f, "7x7 FACT D(6,5): S3 vector 1 element 0 -> byte 256 + 8");
    }
    // ============ 5x5: widths 2,3, full blocks. R_0 = C_0 = {2,3,4}; n_vec 8 and 3; FACT units 1 (64 B) and 1 (36 B -> 64): offsets 0, 1; 128 bytes ============
    // Ordinals F(S0)=1 G(S0)=2 F(S1)=3. First use S0 1, S1 2; last use 2, 3. Pool: S0 G0+0 (8); S1: partner S0 in G0 (beats S0->S1: vertical arm 3, horizontal stream empty) -> G1+0 (3).
    // MEMQ: LOAD S0 (3 words) LOAD S1 (3) STORE S0 CP>=2 (4) STORE S1 CP>=3 (4) END = 15 words, padded 16.
    // COMPQ: TRSM S0 DG>=1, sb 0x1000 (5) | GROUP S0 LD>=2 CP>=1, sb 0x1000 (8 + target 7+1 = 8) | TRSM S1 DG>=2, sb 0 (5) | END = 5+16+5+1 = 27 words, padded 32 = 128 B.
    //   header bytes 4*(5+8+5) = 72, sub-head 28, descriptor 4; END and padding 24. DIAGQ: DIAG S0 LD>=1 (4) | DIAG S1 LD>=2 CP>=2 (5: updated by G(S0)) | END = 10, padded 16.
    //   Counters LD 2, ST 2, CP 3, DG 2, SR 2. Beats 3, same group 0. Peak addresses 8 + 3 = 11.
    {
        vector<int> ptr{0, 2, 5};
        auto blocks = dense_blocks(ptr, {{0,0},{1,0},{0,1},{1,1}});
        Example x(ptr, blocks);
        vector<Entry> ent; for (auto e : blocks) ent.push_back({uint32_t(e.first), uint32_t(e.second), float(100 * e.first + e.second + 1)});
        PlanInput in; in.n = 5; in.sym = &x.sym; in.plan = &x.plan; in.entries = &ent;
        PlanOptions opt; opt.order_mode = 0; opt.merge_alpha = -1; opt.alloc_policy = PlanOptions::FIRST_FIT; PlanArtifacts art; PlanReport r = run_planner(in, opt, &art);
        EXPECT(r.supernodes == 2 && r.groups == 1 && r.targets == 1 && r.arms_v == 1 && r.arms_h == 0 && r.fact_bytes == 128, "5x5 counts");
        EXPECT(art.pool_addr[0] == 0 && art.pool_addr[1] == 0x80000 && r.peak_addresses == 11, "5x5 pool");
        const uint32_t memq_v01[15] = {0x10200008, 0, 0,  0x10300003, 1, 0x00080000,  0x24200008, 0x40000002, 0, 0,  0x24300003, 0x40000003, 1, 0x00080000,  0};
        EXPECT(std::memcmp(art.memq.data(), memq_v01, sizeof memq_v01) == 0, "5x5 MEMQ words (CP waits in the 3-bit counter format)");
        const uint32_t compq_hand[27] = {0x34200000, 0x60000001, 3, 3, 0x1000,
                                         0x28200000, 2, 0x40000001, 5, 3, 1, 0, 0x1000,
                                         0x00380000, 0x00080003, 0x00070007, 0, 0, 1, 0, 0x00300000,
                                         0x34380000, 0x60000002, 0, 0, 0,  0};
        EXPECT(std::memcmp(art.compq.data(), compq_hand, sizeof compq_hand) == 0 && art.compq.size() == 32, "5x5 COMPQ words");
        const uint32_t diagq_hand[10] = {0x14200000, 1, 0, 2,  0x18380000, 2, 0x40000002, 2, 3,  0};
        EXPECT(std::memcmp(art.diagq.data(), diagq_hand, sizeof diagq_hand) == 0 && art.diagq.size() == 16, "5x5 DIAGQ words");
        EXPECT(r.comp_hdr_bytes == 72 && r.comp_sub_bytes == 28 && r.comp_desc_bytes == 4 && r.comp_pad_bytes == 24 && r.mem_bytes == 64 && r.comp_bytes == 128 && r.diag_bytes == 64, "5x5 byte split");
        EXPECT(r.static_ok && r.final_ld == 2 && r.final_st == 2 && r.final_cp == 3 && r.final_dg == 2 && r.final_sr == 2 && r.total_beats == 3 && r.same_group_beats == 0, "5x5 static check, counters, beats");
        EXPECT(fact_at(art, 16) == 201.0f && fact_at(art, 48) == 4.0f && fact_at(art, 96) == 405.0f && r.scatter_missing == 0, "5x5 FACT: L(2,0) byte 16, U(0,3) byte 48, D(4,4) byte 64+32");
    }
    // ============ packed BTF example: n = 11, BTF blocks of size 1, 3, 2 (all <= 4) and 5; HiSLU supernodes (old) [0,1) [1,2) [2,4) [4,6) | [6,8) [8,11) ============
    // The first three blocks (width 1+3+2 = 6) become ONE packed shape (block diagonal, R = C = empty, FACTOR only); the 5-block stays as the two supernodes of the 5x5 case (widths 2,3).
    // Shapes before 6, after 3. FACT: pack 6*6*4 = 144 B -> 3 units; shape 1: 8 vectors * 2 * 4 = 64 -> 1; shape 2: 3*3*4 -> 1; offsets 0, 3, 4; 320 bytes.
    // (The single 1x1 block is not a run of >= 16 1x1 blocks, so it stays in the pack: no PIVCHK.)
    // Ordinals T0=1 T1=2 G1=3 T2=4; first use 1, 2, 3; last use 1, 3, 4. Pool: pack G0+0 (6); shape 1 at first use 2: the pack's last use 1 < 2 so its range is free -> G0+0 (8), LOAD waits SR>=1; shape 2: partner shape 1 (G0) -> G1+0.
    // MEMQ: LOAD P (3) STORE P CP>=1 (4) LOAD S1 SR>=1 (4) LOAD S2 (3) STORE S1 CP>=3 (4) STORE S2 CP>=4 (4) END = 23 words, padded 32.
    // COMPQ: TRSM P DG>=1 sb 0 (5) TRSM S1 DG>=2 sb 0x1000 (5) GROUP S1 LD>=3 CP>=2 sb 0x1000 (8 + 8) TRSM S2 DG>=3 sb 0 (5) END = 32 words = 128 B. header 4*(5+5+8+5) = 92, sub-head 28, descriptor 4, rest 4.
    // DIAGQ: DIAG P LD>=1, dw 3 packed (word2 = 3 | 1 << 5 = 0x23) (4) DIAG S1 LD>=2 (4) DIAG S2 LD>=3 CP>=3 (5) END = 14 words, padded 16 = 64 B.
    {
        vector<int> ptr{0, 1, 2, 4, 6, 8, 11};
        auto blocks = dense_blocks(ptr, {{0,0},{1,1},{2,2},{1,2},{2,1},{3,3},{4,4},{5,5},{4,5},{5,4}});
        Example x(ptr, blocks);
        vector<Entry> ent; for (auto e : blocks) ent.push_back({uint32_t(e.first), uint32_t(e.second), float(100 * e.first + e.second + 1)});
        PlanInput in; in.n = 11; in.sym = &x.sym; in.plan = &x.plan; in.entries = &ent; in.btf_bounds = {0, 1, 4, 6, 11};
        PlanOptions opt; opt.order_mode = 0; opt.merge_alpha = -1; opt.alloc_policy = PlanOptions::FIRST_FIT; PlanArtifacts art; PlanReport r = run_planner(in, opt, &art);
        EXPECT(r.supernodes_hislu == 6 && r.factors_before == 6 && r.factors_after == 3 && r.packs == 1 && r.blocks_btf == 4 && r.blocks_small == 3 && r.blocks_packed == 3, "pack example counts");
        EXPECT(art.diag_w == vector<uint8_t>({3, 2, 3}), "pack example: largest block of the pack (sizes 1, 3, 2) = 3");
        EXPECT(art.width == vector<uint32_t>({6, 2, 3}) && art.first == vector<uint32_t>({0, 6, 8}) && art.packed == vector<char>({1, 0, 0}) && art.R_len == vector<uint32_t>({0, 3, 0}), "pack example shapes");
        EXPECT(art.fact_off == vector<uint32_t>({0, 3, 4}) && r.fact_bytes == 320, "pack example FACT offsets");
        EXPECT(art.pool_addr == vector<uint32_t>({0, 0, 0x80000}) && r.peak_addresses == 11, "pack example pool");
        const uint32_t memq_hand[23] = {0x10600006, 0, 0,  0x24600006, 0x40000001, 0, 0,  0x14200008, 0x80000001, 3, 0,  0x10300003, 4, 0x00080000,
                                        0x24200008, 0x40000003, 3, 0,  0x24300003, 0x40000004, 4, 0x00080000,  0};
        EXPECT(std::memcmp(art.memq.data(), memq_hand, sizeof memq_hand) == 0 && art.memq.size() == 32, "pack example MEMQ words");
        const uint32_t compq_hand[32] = {0x34600000, 0x60000001, 0, 0, 0,
                                         0x34200000, 0x60000002, 3, 3, 0x1000,
                                         0x28200000, 3, 0x40000002, 5, 3, 1, 3, 0x1000,
                                         0x00380000, 0x00080003, 0x00070007, 0, 0, 1, 0, 0x00300000,
                                         0x34380000, 0x60000003, 0, 0, 0,  0};
        EXPECT(std::memcmp(art.compq.data(), compq_hand, sizeof compq_hand) == 0 && art.compq.size() == 32, "pack example COMPQ words");
        const uint32_t diagq_hand[14] = {0x14600000, 1, 0, 0x23,  0x14200000, 2, 6, 2,  0x18380000, 3, 0x40000003, 8, 3,  0};
        EXPECT(std::memcmp(art.diagq.data(), diagq_hand, sizeof diagq_hand) == 0 && art.diagq.size() == 16, "pack example DIAGQ words: dw 3 and the packed bit for the pack");
        EXPECT(r.comp_hdr_bytes == 92 && r.comp_sub_bytes == 28 && r.comp_desc_bytes == 4 && r.comp_pad_bytes == 4 && r.total_bytes == 320 + 128 + 128 + 64, "pack example byte split");
        EXPECT(r.static_ok && r.final_ld == 3 && r.final_st == 3 && r.final_cp == 4 && r.final_dg == 3 && r.pivchks == 0, "pack example static check and counters");
        EXPECT(fact_at(art, 0) == 1.0f && fact_at(art, 36) == 104.0f && fact_at(art, 80) == 303.0f && fact_at(art, 136) == 505.0f, "pack example FACT inside the pack: (0,0) byte 0; (1,3) vec 1 el 3 -> 36; (3,2) -> 80; (5,4) -> 136");
        EXPECT(fact_at(art, 208) == 807.0f && fact_at(art, 252) == 711.0f && fact_at(art, 288) == 1011.0f, "pack example FACT: L(8,6) byte 192+16; U(7,10) byte 192+60; D(10,10) byte 256+32");
        // without packing the six HiSLU supernodes stay
        PlanOptions o2; o2.order_mode = 0; o2.pack_btf = false; o2.merge_alpha = -1; PlanReport r2 = run_planner(in, o2, nullptr);
        EXPECT(r2.factors_after == 6 && r2.packs == 0 && r2.static_ok, "pack example without packing");
        // I1 with runs >= 1: the only 1x1 block (block 0, column 0) leaves the pack and becomes a unit segment; the 3- and 2-blocks still pack (width 5, columns 1..5).
        //  FACT: pack 5*5*4 = 100 B -> 2 units (0..1), S1 unit 2, S2 unit 3, the unit segment (1 FP32) unit 4: 320 bytes; its value is entry (0,0) = 1.
        //  MEMQ: the PIVCHK (op 3, n = 1, hbm 4, col0 0) follows the last LOAD and precedes the STOREs behind it.
        PlanOptions o3; o3.order_mode = 0; o3.merge_alpha = -1; o3.unit_run_min = 1; PlanArtifacts a3; PlanReport r3 = run_planner(in, o3, &a3);
        EXPECT(r3.unit_blocks == 1 && r3.blocks_size1 == 1 && r3.pivchks == 1 && a3.width == vector<uint32_t>({5, 2, 3}) && a3.first == vector<uint32_t>({1, 6, 8}) && r3.static_ok, "I1: the 1x1 block goes to PIVCHK, the rest packs");
        EXPECT(a3.unit_first == vector<uint32_t>({0}) && a3.unit_n == vector<uint32_t>({1}) && a3.unit_off == vector<uint32_t>({4}) && r3.fact_bytes == 320 && fact_at(a3, 256) == 1.0f && r3.scatter_missing == 0, "I1: unit segment at FACT unit 4 holds (0,0)");
        {
            size_t p = 0, last_load_end = 0, piv = ~size_t(0), first_store_after = ~size_t(0); MemInstr m;
            while (dec_mem(a3.memq.data() + p, a3.memq.data() + a3.memq.size(), m) == 0 && m.op != OP_END) {
                if (m.op == MEM_LOAD) last_load_end = p + m.words();
                if (m.op == MEM_PIVCHK) { piv = p; EXPECT(m.n_vec == 1 && m.hbm_addr == 4 && m.col0 == 0 && m.nwait == 0 && a3.memq[p] == 0x30000001u, "PIVCHK words: 0x30000001, hbm 4, col0 0"); }
                if (m.op == MEM_STORE && piv != ~size_t(0) && first_store_after == ~size_t(0)) first_store_after = p;
                p += m.words();
            }
            EXPECT(piv == last_load_end && first_store_after == piv + 3, "PIVCHK placed right after the last LOAD");
        }
        o3.unit_run_min = 2; PlanReport r4 = run_planner(in, o3, nullptr); EXPECT(r4.unit_blocks == 0 && r4.packs == 1 && r4.pivchks == 0, "I1 with runs >= 2: a single 1x1 block stays in the pack");
    }
    // ============ PIVCHK only: 20 1x1 BTF blocks (a diagonal matrix): no shape at all. FACT = one unit segment of 20 FP32 = 80 B -> 2 units (128 B).
    //  MEMQ: PIVCHK n 20 hbm 0 col0 0 (3 words) END; COMPQ: END; DIAGQ: END. Counters all 0.
    {
        vector<int> ptr; for (int i = 0; i <= 20; ++i) ptr.push_back(i); std::set<std::pair<int,int>> e; for (int i = 0; i < 20; ++i) e.insert({i, i});
        Example x(ptr, e); vector<Entry> ent; for (int i = 0; i < 20; ++i) ent.push_back({uint32_t(i), uint32_t(i), float(i + 1)});
        PlanInput in; in.n = 20; in.sym = &x.sym; in.plan = &x.plan; in.entries = &ent; for (int i = 0; i <= 20; ++i) in.btf_bounds.push_back(i);
        PlanOptions o; o.order_mode = 0; PlanArtifacts a; PlanReport r = run_planner(in, o, &a);
        EXPECT(r.supernodes == 0 && r.unit_blocks == 20 && r.pivchks == 1 && r.fact_bytes == 128 && r.static_ok, "diagonal 20x20: one PIVCHK, no shape");
        EXPECT(take(a.memq, 0, 4) == vector<uint32_t>({0x30000014, 0, 0, 0}) && a.compq[0] == 0 && a.diagq[0] == 0, "diagonal 20x20: MEMQ = PIVCHK n 20, END; COMPQ and DIAGQ = END");
        EXPECT(fact_at(a, 0) == 1.0f && fact_at(a, 76) == 20.0f && fact_at(a, 80) == 0.0f, "diagonal 20x20: values in column order, zero padding");
    }
    // ============ next-fit (the default policy) on the 7x7: S0 G0+0, S2 G1+0, S3 G0+10 as before; S1 (first use 3): S0's range is free again but next-fit continues after S3: G0+12, so its LOAD needs no STORE wait.
    //  MEMQ: LOAD S0, S2, S3, S1 (3 + 3 + 3 + 3 words), STORE S0 (CP>=2), S1 (CP>=4), S2 (CP>=6), S3 (CP>=7) (4 words each), END = 29 words, padded 32.
    {
        vector<int> ptr{0, 2, 3, 5, 7}; auto pat = dense_blocks(ptr, {{0,0},{2,0},{3,0}, {1,1},{2,1}, {0,2},{1,2},{2,2},{3,2}, {0,3},{2,3},{3,3}});
        Example x(ptr, pat); PlanInput in; in.n = 7; in.sym = &x.sym; in.plan = &x.plan; PlanOptions opt; opt.order_mode = 0; opt.merge_alpha = -1; PlanArtifacts art; PlanReport r = run_planner(in, opt, &art);
        EXPECT(art.pool_addr == vector<uint32_t>({0x00000, 0x0000c, 0x80000, 0x0000a}) && r.static_ok, "7x7 next-fit allocation: S1 at G0+12");
        const uint32_t memq_hand[29] = {0x1020000a, 0, 0,  0x10200006, 3, 0x80000,  0x10200002, 4, 0xa,  0x10100005, 2, 0xc,
                                        0x2420000a, 0x40000002, 0, 0,  0x24100005, 0x40000004, 2, 0xc,  0x24200006, 0x40000006, 3, 0x80000,  0x24200002, 0x40000007, 4, 0xa,  0};
        EXPECT(std::memcmp(art.memq.data(), memq_hand, sizeof memq_hand) == 0 && art.memq.size() == 32, "7x7 next-fit MEMQ words");
        // ring (negative 2 of ISA_v0.1): with next-fit LOAD S1 has no wait, so DIAG S1 (LD >= 4) can run right after the LOADs. The R = 8 streams carry no ring wait;
        // checked with INV_RING_DEPTH = 1, DIAG S1 would overwrite slot 0 before TRSM S0 consumed it, although every queue reaches END. The R = 1 plan adds CP >= 1.
        {
            StaticCheckOptions so; so.ring_depth = 1;
            StaticCheckResult rr = static_check(art.memq.data(), art.memq.size(), art.compq.data(), art.compq.size(), art.diagq.data(), art.diagq.size(), so);
            EXPECT(rr.ring_overwrite && !rr.ok && !rr.deadlock, "static check: ring overwrite with R = 1 is reported although every queue reaches END");
            PlanOptions o1 = opt; o1.ring_depth = 1; PlanReport r1 = run_planner(in, o1, nullptr); EXPECT(r1.static_ok, "the R = 1 plan passes the R = 1 check");
        }
        // earliest-freed on the same input: free blocks are [0,10) (released at S0's last use 2) and the untouched rest; the block released earliest that fits is the initial one (time 0) -> G0+12 as well here
        PlanOptions oe; oe.order_mode = 0; oe.merge_alpha = -1; oe.alloc_policy = PlanOptions::EARLIEST_FREED; PlanArtifacts ae; PlanReport re = run_planner(in, oe, &ae);
        EXPECT(re.static_ok && ae.pool_addr[1] == 0x0000c, "7x7 earliest-freed: S1 takes the never-used space (release time 0) rather than S0's range");
    }
    // ============ relaxed merge: tridiagonal 3x3 of width-1 supernodes (n <= 4: no packing). S0: R = C = {1} (3 elements), S1: R = C = {2} (3), S2: 1.
    //  merge (S0,S1): w2, R = C = {2}: 4 vectors x 2 = 8 against 6 -> 2 added elements (1/3): only for alpha >= 1/3.  merge (S1,S2): 2 x 2 = 4 against 3 + 1 = 4 -> 0 added.
    //  alpha < 0: 3 shapes; alpha 0: {S0}, {S1,S2} = 2 shapes (1 merge); alpha 0.25: same; alpha 0.5: (S0,S1) merges, then with S2 (3 x 3 = 9 against 8 + 1 = 9): one shape of width 3 (2 merges).
    {
        vector<int> ptr{0, 1, 2, 3}; std::set<std::pair<int,int>> e = {{0,0},{1,0},{0,1},{1,1},{2,1},{1,2},{2,2}};
        Example x(ptr, e); PlanInput in; in.n = 3; in.sym = &x.sym; in.plan = &x.plan;
        auto go = [&](double alpha, uint64_t shapes, uint64_t merges, const char* what) { PlanOptions o; o.order_mode = 0; o.pack_btf = false; o.merge_alpha = alpha; PlanReport r = run_planner(in, o, nullptr); EXPECT(r.supernodes == shapes && r.merged == merges && r.static_ok, what); };
        go(-1, 3, 0, "merge off: 3 shapes"); go(0, 2, 1, "alpha 0: only the zero-cost merge"); go(0.25, 2, 1, "alpha 0.25"); go(0.5, 1, 2, "alpha 0.5: one shape");
        PlanOptions o; o.order_mode = 0; o.pack_btf = false; o.merge_alpha = 0.5; PlanArtifacts a; PlanReport r = run_planner(in, o, &a);
        EXPECT(a.width == vector<uint32_t>({3}) && r.stored_elements == 9 && r.groups == 0 && r.inflow_beats == 0, "alpha 0.5: one shape of width 3, 9 elements, no group");
        // width cap: dense 20x20 of width-1 supernodes merges into 16 + 4
        vector<int> p20; for (int i = 0; i <= 20; ++i) p20.push_back(i); std::set<std::pair<int,int>> d; for (int i = 0; i < 20; ++i) for (int j = 0; j < 20; ++j) d.insert({i, j});
        Example y(p20, d); PlanInput i2; i2.n = 20; i2.sym = &y.sym; i2.plan = &y.plan; PlanOptions o2; o2.order_mode = 0; o2.merge_alpha = 0; PlanArtifacts a2; PlanReport r2 = run_planner(i2, o2, &a2);
        EXPECT(a2.width == vector<uint32_t>({16, 4}) && r2.merged == 18 && r2.static_ok, "dense 20x20: widths 16 and 4");
        // symbolic closure: n = 4, width-1 supernodes, entries (0,0) (1,0) (3,0) (1,1) (1,2) (2,2) (3,3) (closed as it is: U(0,.) is empty, so L(3,0) creates no fill).
        //  merge S0 into S1 (R_0 = {1,3}: first row 1 is in S1): merged w 2, R = {3}, C = {2}; added elements (2+1+1)*2 - [(1+2+0) + (1+0+1)] = 8 - 5 = 3 <= 0.75 x 5.
        //  The merged block is dense, so L(3, cols 0..1) x U(rows 0..1, col 2) creates (3,2): R_2 = {} must become {3} (closure fill 1 element). Without the closure the
        //  vertical arm merged -> S2 streams row 3, which S2 does not have.
        {
            std::set<std::pair<int,int>> ce = {{0,0},{1,0},{3,0},{1,1},{1,2},{2,2},{3,3}}; vector<int> p4{0, 1, 2, 3, 4};
            Example z(p4, ce); PlanInput iz; iz.n = 4; iz.sym = &z.sym; iz.plan = &z.plan; vector<Entry> ent; for (auto q : ce) ent.push_back({uint32_t(q.first), uint32_t(q.second), 1.0f});
            iz.entries = &ent; PlanOptions oz; oz.order_mode = 0; oz.pack_btf = false; oz.merge_alpha = 0.75; PlanArtifacts az; PlanReport rz = run_planner(iz, oz, &az);
            EXPECT(rz.merged == 1 && rz.closure_fill == 1 && rz.static_ok && rz.scatter_missing == 0, "closure: one merge, one closure element, static check ok");
            EXPECT(az.width == vector<uint32_t>({2, 1, 1}) && az.R_len == vector<uint32_t>({1, 1, 0}) && az.C_len == vector<uint32_t>({1, 0, 0}), "closure: R_2 = {3}");
            oz.merge_alpha = 0.5; PlanReport r5 = run_planner(iz, oz, nullptr); EXPECT(r5.merged == 0 && r5.closure_fill == 0, "closure example: 3 > 0.5 x 5, no merge");
        }

    }
    // ============ position-type descriptor: n = 5, widths 1,2,2. S0 (col 0): R_0 = {1,3}, C_0 = {1}; S1 (cols 1,2): R_1 = {3,4}; S0 -> S1: vertical arm only, stream rows {1,3},
    //  positions: row 1 is diagonal row 0 of S1, row 3 is R_1[0] = position w_o + 0 = 2: [0,2] -> two segments (2 words) against one position word (0 | 2<<16): positions (type 1).
    {
        vector<int> ptr{0, 1, 3, 5};
        std::set<std::pair<int,int>> e = {{0,0},{1,0},{3,0},{0,1},{1,1},{1,2},{2,1},{2,2},{3,1},{3,2},{4,1},{4,2},{3,3},{3,4},{4,3},{4,4}};
        Example x(ptr, e); PlanInput in; in.n = 5; in.sym = &x.sym; in.plan = &x.plan; PlanOptions po; po.order_mode = 0; po.pack_btf = false; po.merge_alpha = -1; PlanArtifacts art; PlanReport r = run_planner(in, po, &art);
        EXPECT(r.static_ok && art.R_len[0] == 2 && art.C_len[0] == 1, "positions example plan");
        TrsmInstr f; GroupHeader gh; TargetRec t; size_t p = 0;
        EXPECT(dec_trsm(art.compq.data() + p, art.compq.data() + art.compq.size(), f) == 0, "decode TRSM S0"); p += f.words();
        EXPECT(dec_group_header(art.compq.data() + p, art.compq.data() + art.compq.size(), gh) == 0 && gh.n_targets == 1, "one target"); p += gh.header_words();
        EXPECT(dec_target(art.compq.data() + p, art.compq.data() + art.compq.size(), t) == 0, "decode target");
        EXPECT(t.vtype == 1 && t.htype == 0 && t.v_nw == 1 && t.h_nw == 0 && t.vdesc[0] == 0x00020000u && t.vmask == 1 && t.hmask == 1 && t.vres0 == 0 && t.vstream == 0, "positions example: type 1, descriptor word 0x00020000");
    }
    // ============ deadlock negative (ISA_v0 section 7, three queues): MEMQ = LOAD S0 | STORE S0 (CP>=2) | LOAD S1, DIAGQ = DIAG S0 (LD>=1) | DIAG S1 (LD>=2),
    //  COMPQ = TRSM S0 (DG>=1) | TRSM S1 (DG>=2). STORE S0 needs CP 2 = TRSM S1, which needs DIAG S1, which needs LOAD S1, which is behind the STORE. ============
    {
        vector<uint32_t> mem, comp, dq; Wait w;
        enc_mem(mem, MEM_LOAD, 1, 1, 0, 0, nullptr, 0);
        w = {CP, 2}; enc_mem(mem, MEM_STORE, 1, 1, 0, 0, &w, 1);
        enc_mem(mem, MEM_LOAD, 1, 1, 1, 1, nullptr, 0);
        mem.push_back(0);
        w = {LD, 1}; enc_diag(dq, 1, 0, 0, 1, 0, &w, 1); w = {LD, 2}; enc_diag(dq, 1, 1, 1, 1, 0, &w, 1); dq.push_back(0);
        w = {DG, 1}; enc_trsm(comp, 1, 0, 0, 0, 0, &w, 1);
        w = {DG, 2}; enc_trsm(comp, 1, 1, 0, 0, 0, &w, 1);
        comp.push_back(0);
        StaticCheckOptions so; so.virtual_pool = true;
        StaticCheckResult sr = static_check(mem.data(), mem.size(), comp.data(), comp.size(), dq.data(), dq.size(), so);
        EXPECT(sr.deadlock && !sr.ok, "deadlock example is reported as a deadlock");
        EXPECT(sr.deadlock_detail.find("MEMQ stuck at word 3 waiting CP>=2") != std::string::npos && sr.deadlock_detail.find("COMPQ stuck at word 5 waiting DG>=2") != std::string::npos
               && sr.deadlock_detail.find("DIAGQ stuck at word 4 waiting LD>=2") != std::string::npos, "deadlock detail names the three stuck instructions and their unmet waits");
        EXPECT(sr.final_ld == 1 && sr.final_st == 0 && sr.final_cp == 1 && sr.final_dg == 1, "deadlock counters at the stall: LD 1, ST 0, CP 1, DG 1");
        // the same streams with LOAD S1 moved in front of the STORE: no deadlock, but the missing second STORE is reported
        vector<uint32_t> mem2; w = {CP, 2};
        enc_mem(mem2, MEM_LOAD, 1, 1, 0, 0, nullptr, 0); enc_mem(mem2, MEM_LOAD, 1, 1, 1, 1, nullptr, 0); enc_mem(mem2, MEM_STORE, 1, 1, 0, 0, &w, 1); mem2.push_back(0);
        StaticCheckResult s2 = static_check(mem2.data(), mem2.size(), comp.data(), comp.size(), dq.data(), dq.size(), so);
        EXPECT(!s2.deadlock && !s2.ok, "reordered MEMQ does not deadlock but the missing STORE is reported");
    }
    std::printf("ALL CHECKS PASSED (%d checks)\n", g_checks);
    return 0;
}
