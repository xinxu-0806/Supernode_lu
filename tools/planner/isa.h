// isa.h — ISA_v0.2 (docs/ISA_v0.1.md + docs/ISA_v0.2_DELTA.md) word-level encoder/decoder shared by the planner, the static checker, the golden and the cycle model.
// Everything here is header-only. Streams are sequences of little-endian 32-bit words. Three queues: MEMQ, COMPQ, DIAGQ.
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace isa {
constexpr uint32_t ISA_VERSION = 0x0002;            // read-only register ISA_VERSION: major 0, minor 2
constexpr uint32_t OP_END = 0;
constexpr uint32_t MEM_LOAD = 1, MEM_STORE = 2, MEM_PIVCHK = 3;
constexpr uint32_t COMP_RSVD_FACTOR = 1, COMP_APPLY = 2, COMP_TRSM = 3;   // COMPQ 0x1 (v0 FACTOR) is an illegal opcode in v0.1
constexpr uint32_t DIAG_DIAG = 1;
enum Counter : uint32_t { LD = 0, ST = 1, CP = 2, DG = 3, SR = 4, NCOUNTERS = 5 };
constexpr uint32_t MAX_W = 16, MAX20 = (1u << 20) - 1, MAX_SEG_LEN = 4095, MAX_WAIT = (1u << 29) - 1;
constexpr uint32_t SRC_BUF_VECS = 4096;             // source buffer (SPEC 3.3), statically allocated by the planner (ISA_v0.2: sb_off / sb_en in TRSM and APPLY_GROUP)
constexpr uint32_t DEFAULT_RING = 8;                // INV_RING_DEPTH default (D2, review 2026-11-30)
inline const char* counter_name(uint32_t c) { static const char* n[] = {"LD", "ST", "CP", "DG", "SR"}; return c < NCOUNTERS ? n[c] : "?"; }

struct Wait { uint32_t counter = 0, value = 0; };
// ---- decoded instructions ----
struct MemInstr {                 // LOAD / STORE / PIVCHK / END. PIVCHK: n_vec = n (number of 1x1 blocks), w = 0, hbm_addr, col0
    uint32_t op = 0, nwait = 0; Wait waits[2]; uint32_t w = 0, n_vec = 0, hbm_addr = 0, pool_addr = 0, col0 = 0;
    uint32_t words() const { return op == OP_END ? 1 + nwait : 3 + nwait; }
};
struct DiagInstr { uint32_t nwait = 0; Wait waits[2]; uint32_t w = 0, pool_addr = 0, col0 = 0, dw = 0, packed = 0; uint32_t words() const { return 3 + nwait; } };
struct TrsmInstr { uint32_t nwait = 0; Wait waits[2]; uint32_t w = 0, pool_addr = 0, R = 0, C = 0, sb_off = 0, sb_en = 0; uint32_t words() const { return 4 + nwait; } };
struct TargetRec {
    uint32_t o_col = 0, o_row = 0, w_o = 0, vtype = 0, htype = 0, same_group = 0, rsvd_t0 = 0;
    uint32_t vmask = 0, hmask = 0, vres0 = 0, vstream = 0, v_nw = 0, h_nw = 0;
    uint32_t t1_rsvd = 0, t3_rsvd = 0, t4_rsvd = 0, t5_rsvd = 0, t6_rsvd = 0;
    const uint32_t* vdesc = nullptr; const uint32_t* hdesc = nullptr;        // point into the stream buffer
    uint32_t words() const { return 7 + v_nw + h_nw; }
};
struct GroupHeader { uint32_t nwait = 0; Wait waits[2]; uint32_t w_s = 0, pool_s = 0, n_col_vec = 0, n_row_vec = 0, n_targets = 0, hbm_s = 0, sb_off = 0, sb_en = 0; uint32_t rsvd = 0;
    uint32_t header_words() const { return 6 + nwait; } };
// source-buffer word (ISA_v0.2): [11:0] sb_off, [12] sb_en, [31:13] = 0. Vector i (>= w) of the L-shape is at source-buffer slot (sb_off + i - w) mod 4096.
inline uint32_t sb_word(uint32_t off, uint32_t en) { return (off & 0xFFFu) | (en ? 1u << 12 : 0u); }
inline uint32_t sb_slot(uint32_t sb_off, uint32_t i, uint32_t w) { return (sb_off + i - w) & (SRC_BUF_VECS - 1); }

// ---- encoders (append to a word vector) ----
inline uint32_t word0(uint32_t op, uint32_t nwait, uint32_t low26) { return (op << 28) | (nwait << 26) | low26; }
inline uint32_t wait_word(const Wait& w) { return (w.counter << 29) | w.value; }
template <class V> inline void put_waits(V& out, const Wait* w, uint32_t n) { for (uint32_t i = 0; i < n; ++i) out.push_back(wait_word(w[i])); }
template <class V> void enc_mem(V& out, uint32_t op, uint32_t w, uint32_t n_vec, uint32_t hbm, uint32_t pool, const Wait* waits, uint32_t nwait) {
    out.push_back(word0(op, nwait, (w << 20) | n_vec)); put_waits(out, waits, nwait); out.push_back(hbm); out.push_back(pool);
}
template <class V> void enc_pivchk(V& out, uint32_t n, uint32_t hbm, uint32_t col0, const Wait* waits, uint32_t nwait) {
    out.push_back(word0(MEM_PIVCHK, nwait, n)); put_waits(out, waits, nwait); out.push_back(hbm); out.push_back(col0);
}
template <class V> void enc_diag(V& out, uint32_t w, uint32_t pool, uint32_t col0, uint32_t dw, uint32_t packed, const Wait* waits, uint32_t nwait) {
    out.push_back(word0(DIAG_DIAG, nwait, (w << 20) | pool)); put_waits(out, waits, nwait); out.push_back(col0); out.push_back(dw | (packed << 5));
}
template <class V> void enc_trsm(V& out, uint32_t w, uint32_t pool, uint32_t R, uint32_t C, uint32_t sb, const Wait* waits, uint32_t nwait) {
    out.push_back(word0(COMP_TRSM, nwait, (w << 20) | pool)); put_waits(out, waits, nwait); out.push_back(R); out.push_back(C); out.push_back(sb);
}
template <class V> void enc_group_header(V& out, uint32_t w_s, uint32_t pool_s, uint32_t n_col, uint32_t n_row, uint32_t n_targets, uint32_t hbm_s, uint32_t sb, const Wait* waits, uint32_t nwait) {
    out.push_back(word0(COMP_APPLY, nwait, (w_s << 20) | pool_s)); put_waits(out, waits, nwait); out.push_back(n_col); out.push_back(n_row); out.push_back(n_targets); out.push_back(hbm_s); out.push_back(sb);
}
template <class V> void enc_target(V& out, const TargetRec& t, const uint32_t* vd, const uint32_t* hd) {
    out.push_back(t.o_col | (t.w_o << 20) | (t.vtype << 25) | (t.htype << 26) | (t.same_group << 27));
    out.push_back(t.o_row); out.push_back(t.vmask | (t.hmask << 16)); out.push_back(t.vres0); out.push_back(t.vstream); out.push_back(t.v_nw); out.push_back(t.h_nw);
    for (uint32_t i = 0; i < t.v_nw; ++i) out.push_back(vd[i]);
    for (uint32_t i = 0; i < t.h_nw; ++i) out.push_back(hd[i]);
}

// ---- decoders. Each returns 0 on success or an error code (see err_name) and never reads past `end`. ----
enum Err : int { OK = 0, E_TRUNC = 1, E_OPCODE = 2, E_NWAIT = 3, E_COUNTER = 4, E_RSVD = 5, E_FIELD = 6 };
inline const char* err_name(int e) { static const char* n[] = {"ok", "truncated stream", "illegal opcode", "nwait = 3", "reserved counter id", "non-zero reserved bit", "field out of range"}; return n[e]; }
inline int dec_waits(const uint32_t* p, const uint32_t* end, uint32_t nwait, Wait* w) {
    if (p + nwait > end) return E_TRUNC;
    for (uint32_t i = 0; i < nwait; ++i) { w[i].counter = p[i] >> 29; w[i].value = p[i] & MAX_WAIT; if (w[i].counter >= NCOUNTERS) return E_COUNTER; if (w[i].value == 0) return E_FIELD; }
    return OK;
}
// END of any queue: word0 = 0 with nwait in [27:26] and no other bit
inline int dec_end(const uint32_t* p, const uint32_t* end, uint32_t& nwait, Wait* w) {
    if (p >= end) return E_TRUNC;
    nwait = (*p >> 26) & 3; if (nwait == 3) return E_NWAIT; if (*p & 0x03FFFFFFu) return E_RSVD;
    return dec_waits(p + 1, end, nwait, w);
}
inline int dec_mem(const uint32_t* p, const uint32_t* end, MemInstr& m) {
    if (p >= end) return E_TRUNC;
    uint32_t w0 = *p; m = MemInstr(); m.op = w0 >> 28; m.nwait = (w0 >> 26) & 3;
    if (m.nwait == 3) return E_NWAIT;
    if (m.op == OP_END) { if (w0 & 0x03FFFFFFu) return E_RSVD; return dec_waits(p + 1, end, m.nwait, m.waits); }
    if (m.op != MEM_LOAD && m.op != MEM_STORE && m.op != MEM_PIVCHK) return E_OPCODE;
    if (w0 & (1u << 25)) return E_RSVD;
    m.w = (w0 >> 20) & 31; m.n_vec = w0 & 0xFFFFF;
    if (int e = dec_waits(p + 1, end, m.nwait, m.waits)) return e;
    const uint32_t* b = p + 1 + m.nwait; if (b + 2 > end) return E_TRUNC;
    m.hbm_addr = b[0];
    if (m.op == MEM_PIVCHK) { if (m.w) return E_RSVD; m.col0 = b[1]; if (m.n_vec < 1) return E_FIELD; return OK; }
    m.pool_addr = b[1] & 0xFFFFF; if (b[1] >> 20) return E_RSVD;
    if (m.w < 1 || m.w > MAX_W || m.n_vec < 1) return E_FIELD;
    return OK;
}
inline int dec_diag(const uint32_t* p, const uint32_t* end, DiagInstr& d) {
    if (p >= end) return E_TRUNC;
    uint32_t w0 = *p; d = DiagInstr(); d.nwait = (w0 >> 26) & 3;
    if ((w0 >> 28) != DIAG_DIAG) return E_OPCODE;
    if (d.nwait == 3) return E_NWAIT; if (w0 & (1u << 25)) return E_RSVD;
    d.w = (w0 >> 20) & 31; d.pool_addr = w0 & 0xFFFFF;
    if (int e = dec_waits(p + 1, end, d.nwait, d.waits)) return e;
    const uint32_t* b = p + 1 + d.nwait; if (b + 2 > end) return E_TRUNC;
    d.col0 = b[0]; d.dw = b[1] & 31; d.packed = (b[1] >> 5) & 1; if (b[1] >> 6) return E_RSVD;
    if (d.w < 1 || d.w > MAX_W || d.dw < 1 || d.dw > d.w) return E_FIELD;
    return OK;
}
inline int dec_trsm(const uint32_t* p, const uint32_t* end, TrsmInstr& t) {
    if (p >= end) return E_TRUNC;
    uint32_t w0 = *p; t = TrsmInstr(); t.nwait = (w0 >> 26) & 3;
    if (t.nwait == 3) return E_NWAIT; if (w0 & (1u << 25)) return E_RSVD;
    t.w = (w0 >> 20) & 31; t.pool_addr = w0 & 0xFFFFF;
    if (int e = dec_waits(p + 1, end, t.nwait, t.waits)) return e;
    const uint32_t* b = p + 1 + t.nwait; if (b + 3 > end) return E_TRUNC;
    t.R = b[0]; t.C = b[1]; t.sb_off = b[2] & 0xFFF; t.sb_en = (b[2] >> 12) & 1; if (b[2] >> 13) return E_RSVD;
    if (t.w < 1 || t.w > MAX_W || t.R > MAX20 || t.C > MAX20 || (t.sb_en && t.R + t.C > SRC_BUF_VECS)) return E_FIELD;
    return OK;
}
inline int dec_group_header(const uint32_t* p, const uint32_t* end, GroupHeader& g) {
    if (p >= end) return E_TRUNC;
    uint32_t w0 = *p; g = GroupHeader(); g.nwait = (w0 >> 26) & 3;
    if (g.nwait == 3) return E_NWAIT; if (w0 & (1u << 25)) return E_RSVD;
    g.w_s = (w0 >> 20) & 31; g.pool_s = w0 & 0xFFFFF;
    if (int e = dec_waits(p + 1, end, g.nwait, g.waits)) return e;
    const uint32_t* b = p + 1 + g.nwait; if (b + 5 > end) return E_TRUNC;
    g.n_col_vec = b[0]; g.n_row_vec = b[1]; g.n_targets = b[2]; g.hbm_s = b[3]; g.sb_off = b[4] & 0xFFF; g.sb_en = (b[4] >> 12) & 1; if (b[4] >> 13) return E_RSVD;
    if ((g.n_col_vec | g.n_row_vec) >> 20) return E_RSVD;
    if (g.w_s < 1 || g.w_s > MAX_W || g.n_targets < 1 || g.n_col_vec < g.w_s || (g.sb_en && g.n_col_vec - g.w_s + g.n_row_vec > SRC_BUF_VECS)) return E_FIELD;
    return OK;
}
// target record at p; fills t (descriptor pointers refer to the stream).
inline int dec_target(const uint32_t* p, const uint32_t* end, TargetRec& t) {
    if (p + 7 > end) return E_TRUNC;
    t = TargetRec(); uint32_t t0 = p[0];
    t.o_col = t0 & 0xFFFFF; t.w_o = (t0 >> 20) & 31; t.vtype = (t0 >> 25) & 1; t.htype = (t0 >> 26) & 1; t.same_group = (t0 >> 27) & 1; t.rsvd_t0 = t0 >> 28;
    t.o_row = p[1] & 0xFFFFF; t.t1_rsvd = p[1] >> 20; t.vmask = p[2] & 0xFFFF; t.hmask = p[2] >> 16;
    t.vres0 = p[3] & 0xFFFFF; t.t3_rsvd = p[3] >> 20; t.vstream = p[4] & 0xFFFFF; t.t4_rsvd = p[4] >> 20;
    t.v_nw = p[5] & 0xFFFFF; t.t5_rsvd = p[5] >> 20; t.h_nw = p[6] & 0xFFFFF; t.t6_rsvd = p[6] >> 20;
    if (t.rsvd_t0 | t.t1_rsvd | t.t3_rsvd | t.t4_rsvd | t.t5_rsvd | t.t6_rsvd) return E_RSVD;
    if (p + 7 + t.v_nw + t.h_nw > end) return E_TRUNC;
    t.vdesc = p + 7; t.hdesc = p + 7 + t.v_nw;
    if (t.w_o < 1 || t.w_o > MAX_W) return E_FIELD;
    return OK;
}
inline uint64_t unit_seg_units(uint32_t n) { return (uint64_t(n) * 4 + 63) / 64; }   // FACT units of a PIVCHK segment (n FP32 values, padded to 64 bytes)

// ---- stream file helpers ----
struct WordFile {                  // whole stream in memory (read via fread; fine up to a few GiB)
    std::vector<uint32_t> words;
    bool load(const std::string& path) {
        FILE* f = std::fopen(path.c_str(), "rb"); if (!f) return false;
        std::fseek(f, 0, SEEK_END); long long sz = std::ftell(f); std::fseek(f, 0, SEEK_SET);
        words.resize(size_t(sz) / 4); size_t got = std::fread(words.data(), 4, words.size(), f); std::fclose(f); return got == words.size();
    }
};
inline uint32_t pool_group(uint32_t pool_addr) { return (pool_addr >> 19) & 1; }
// control registers that are not in the streams (docs/ISA_v0.1.md section 1); the planner writes them to isa_regs.txt
struct Regs {
    uint32_t isa_version = ISA_VERSION, pool_group_addrs = 147456, inv_ring_depth = DEFAULT_RING;
    bool load(const std::string& path) {
        FILE* f = std::fopen(path.c_str(), "r"); if (!f) return false; char k[64]; unsigned v; bool ring = false;
        while (std::fscanf(f, " %63[^=]=%u", k, &v) == 2) { std::string s(k); if (s == "ISA_VERSION") isa_version = v; else if (s == "POOL_GROUP_ADDRS") pool_group_addrs = v; else if (s == "INV_RING_DEPTH") { inv_ring_depth = v; ring = true; } }
        std::fclose(f); return ring && isa_version == ISA_VERSION;
    }
    bool save(const std::string& path) const {
        FILE* f = std::fopen(path.c_str(), "w"); if (!f) return false;
        std::fprintf(f, "ISA_VERSION=%u\nPOOL_GROUP_ADDRS=%u\nINV_RING_DEPTH=%u\n", isa_version, pool_group_addrs, inv_ring_depth); std::fclose(f); return true;
    }
};
}  // namespace isa
