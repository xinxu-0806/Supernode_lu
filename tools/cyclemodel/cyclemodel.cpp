#include "cyclemodel.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <sstream>

namespace cyc {
using namespace isa;
using std::vector;
typedef uint64_t u64;

bool Params::load(const std::string& path, std::string& err) {
    std::ifstream f(path); if (!f) { err = "cannot open " + path; return false; }
    std::string line; bool g_sweep = false; vector<uint32_t> srcbuf; vector<Variant> extra, dextra, hextra;
    auto list = [](const std::string& v) { vector<uint32_t> r; std::stringstream ss(v); std::string t; while (std::getline(ss, t, ',')) r.push_back(std::atoi(t.c_str())); return r; };
    while (std::getline(f, line)) {
        size_t h = line.find('#'); if (h != std::string::npos) line.resize(h);
        size_t e = line.find('='); if (e == std::string::npos) continue;
        std::string k = line.substr(0, e), v = line.substr(e + 1);
        while (!k.empty() && k.back() == ' ') k.pop_back(); while (!v.empty() && v[0] == ' ') v.erase(0, 1);
        if (k == "L_rmw") L_rmw = atoi(v.c_str()); else if (k == "drain") drain = atoi(v.c_str()); else if (k == "T_diag_base") T_diag_base = atoi(v.c_str());
        else if (k == "T_diag_per_w") T_diag_per_w = atoi(v.c_str()); else if (k == "T_diag_sq") T_diag_sq = atoi(v.c_str()); else if (k == "T_diag_cu") T_diag_cu = atoi(v.c_str()); else if (k == "T_diag_w1") T_diag_w1 = atoi(v.c_str()); else if (k == "T_diag_den") T_diag_den = atoi(v.c_str()); else if (k == "hbm_lat") hbm_lat = atoi(v.c_str()); else if (k == "freq_mhz") freq_mhz = atof(v.c_str());
        else if (k == "fetch_lat") fetch_lat = atoi(v.c_str()); else if (k == "dec_ahead") dec_ahead = atoi(v.c_str()); else if (k == "preload_rate") preload_rate = atof(v.c_str());
        else if (k == "preload_serial") preload_serial = atoi(v.c_str()) != 0; else if (k == "same_group_cost") same_group_cost = atof(v.c_str()); else if (k == "stream_cost") stream_cost = atof(v.c_str()); else if (k == "stream_cost_w") stream_cost_w = atof(v.c_str()); else if (k == "pivchk_beat") pivchk_beat = atof(v.c_str());
        else if (k == "O_tgt") O_tgt = atoi(v.c_str()); else if (k == "O_diag") O_diag = atoi(v.c_str()); else if (k == "T_diag_overlap") T_diag_overlap = atoi(v.c_str()); else if (k == "defer_window") defer_window = atoi(v.c_str());
        else if (k == "O_op_sweep") O_op_sweep = list(v); else if (k == "dec_wpc_sweep") dec_wpc_sweep = list(v);
        else if (k == "base_O_op") base_O_op = atoi(v.c_str()); else if (k == "base_dec_wpc") base_dec_wpc = atoi(v.c_str());
        else if (k == "g_sweep") g_sweep = atoi(v.c_str()) != 0; else if (k == "src_buffers") srcbuf = list(v);
        else if (k == "prefetch_depths") prefetch_depths = list(v); else if (k == "inflight_limits") inflight_limits = list(v);
        else if (k == "pool_addrs") pool_addrs = atoi(v.c_str());
        else if (k == "hbm_lat_write") hbm_lat_write = atoi(v.c_str());
        else if (k == "mem_serial") mem_serial = atoi(v.c_str()); else if (k == "L_ld_fixed") L_ld_fixed = atoi(v.c_str()); else if (k == "L_st_fixed") L_st_fixed = atoi(v.c_str()); else if (k == "ld_occ_fixed") ld_occ_fixed = atoi(v.c_str()); else if (k == "st_occ_fixed") st_occ_fixed = atoi(v.c_str()); else if (k == "occ_per_vec") occ_per_vec = atof(v.c_str()); else if (k == "st_occ_per_vec") st_occ_per_vec = atof(v.c_str());
        else if (k == "ld_per_vec") ld_per_vec = atof(v.c_str()); else if (k == "st_per_vec") st_per_vec = atof(v.c_str());
        else if (k == "L_pool") L_pool = atoi(v.c_str()); else if (k == "L_exec") L_exec = atoi(v.c_str());
        else if (k == "rd_bw_gbps" || k == "wr_bw_gbps") {   // size:GBps,size:GBps,...
            std::vector<std::pair<uint32_t, double>> t; std::stringstream ss(v); std::string it;
            while (std::getline(ss, it, ',')) { const size_t c = it.find(':'); if (c == std::string::npos) { err = "bad " + k; return false; } t.push_back({(uint32_t)atoi(it.substr(0, c).c_str()), atof(it.substr(c + 1).c_str())}); }
            std::sort(t.begin(), t.end()); (k == "rd_bw_gbps" ? rd_bw : wr_bw) = t; }
        else if (k == "variants" || k == "deferred_variants" || k == "hybrid_variants") {   // labels
            const int which = k == "deferred_variants" ? 1 : k == "hybrid_variants" ? 2 : 0;   // labels t<tdiag>r<drain><s|i>b<src_buffer>[P][Q], comma separated
            std::stringstream ss(v); std::string t;
            while (std::getline(ss, t, ',')) { Variant x; unsigned td, dr, sb; char ind;
                char sfx[16] = {0};
                const int got = std::sscanf(t.c_str(), " t%ur%u%cb%u%15[PQW0-9]", &td, &dr, &ind, &sb, sfx);
                if (got < 4 || (ind != 's' && ind != 'i')) { err = "bad variant " + t; return false; }
                x.tdiag = td; x.drain = dr; x.diag_indep = ind == 'i'; x.src_buffer = sb; x.pack_bd = std::strchr(sfx, 'P') != nullptr; x.diag_pipe = std::strchr(sfx, 'Q') != nullptr; if (const char* q = std::strchr(sfx, 'Q')) x.pipe_max_w = std::atoi(q + 1); x.load_waits_sr = std::strchr(sfx, 'W') != nullptr;
                (which == 1 ? dextra : which == 2 ? hextra : extra).push_back(x); } }
        else { err = "unknown key " + k; return false; }
    }
    vector<Variant> extra_keep = extra;
    if (g_sweep) for (uint32_t t = 0; t < 3; ++t) for (uint32_t d = 0; d < 2; ++d) for (int i = 0; i < 2; ++i) { Variant x; x.tdiag = t; x.drain = d; x.diag_indep = i; if (!(x == Variant())) variants.push_back(x); }
    for (uint32_t k : srcbuf) { Variant x; x.src_buffer = k; variants.push_back(x); }
    for (const Variant& x : extra_keep) { bool dup = false; for (const Variant& y : variants) dup = dup || y == x; if (!dup) variants.push_back(x); }
    deferred_variants = dextra; hybrid_variants = hextra;
    if (L_pool) L_rmw = L_exec + L_pool;   // an update has landed: array pipeline (multiply, tree, subtract) plus the pool write path
    return true;
}
std::string Params::dump() const {
    std::ostringstream s;
    s << "L_rmw=" << L_rmw << "\nL_pool=" << L_pool << "\nL_exec=" << L_exec << "\ndrain=" << drain << "\nT_diag_base=" << T_diag_base << "\nT_diag_per_w=" << T_diag_per_w << "\nT_diag_sq=" << T_diag_sq << "\nT_diag_cu=" << T_diag_cu << "\nT_diag_den=" << T_diag_den << "\nT_diag_w1=" << T_diag_w1 << "\nhbm_lat=" << hbm_lat << "\nfreq_mhz=" << freq_mhz
      << "\nfetch_lat=" << fetch_lat << "\ndec_ahead=" << dec_ahead << "\npreload_rate=" << preload_rate << "\npreload_serial=" << preload_serial << "\nsame_group_cost=" << same_group_cost << "\nO_tgt=" << O_tgt << "\nO_diag=" << O_diag << "\ndefer_window=" << defer_window << "\nbase_O_op=" << base_O_op << "\nbase_dec_wpc=" << base_dec_wpc << "\n";
    return s.str();
}

namespace {
struct Ring { vector<u64> v; size_t n; Ring(size_t a = 1) : v(std::max<size_t>(a, 1), 0), n(0) {}
    u64 limit() const { return n >= v.size() ? v[n % v.size()] : 0; }          // execution start of the item `ahead` positions earlier
    void push(u64 t) { v[n % v.size()] = t; ++n; } };
u64 cdiv(u64 a, u64 b) { return (a + b - 1) / b; }
// cycles at 250 MHz to move `bytes` at the bandwidth the table gives for a transfer of `size` bytes (largest threshold <= size); empty table: 64 B per cycle
u64 xfer_cycles(const std::vector<std::pair<uint32_t, double>>& t, u64 size, u64 bytes, double freq_mhz) {
    if (t.empty()) return cdiv(bytes, 64);
    double g = t.front().second; for (const auto& e : t) if (size >= e.first) g = e.second;
    return (u64)std::ceil(double(bytes) / (g * 1e9 / (freq_mhz * 1e6)));
}

struct Arm { bool present = false, same = false; uint32_t P = 0, n = 0, tgt_group = 0, ws = 1; };

struct Timeline {
    const Params& P; uint32_t o_op, wpc; Variant var; Run run;
    u64 ld_unit = 0, st_unit = 0, mem_disp = 0; vector<u64> ld_starts, st_starts;   // (MemDecode -> unit FIFOs are 8 deep)   // mem_serial: MemLoad / MemStore free, MemDecode's last dispatch
    u64 comp_end = 0, mem_issue_end = 0, mem_done = 0, ld_prev = 0, st_prev = 0, diag_free = 0;
    u64 dec_free[3] = {0, 0, 0};                    // decoder of MEMQ, COMPQ, DIAGQ
    Ring ring[3]; vector<u64> ld_done, st_done, cp_done, sr_done, dg_done; u64 sr_prev = 0, dg_prev = 0;
    vector<u64> dg_start; vector<uint8_t> dg_bind;   // per DIAG: start on the unit, and what delayed that start (LD, CP, or NCOUNTERS = decode / the unit itself)
    // DIAG pool accesses not yet matched against the array: per group, (start, end, accesses) in DIAG order
    struct DiagAcc { u64 ds, de; uint32_t n; }; std::deque<DiagAcc> dacc[2];
    // group state
    u64 g_start = 0, cur_end = 0, pl_done = 0, end1 = 0, end2 = 0; bool prev_same = false, have_prev = false;
    Timeline(const Params& p, uint32_t oo, uint32_t w, const Variant& v) : P(p), o_op(oo), wpc(w), var(v) {
        for (auto& r : ring) r = Ring(p.dec_ahead);
        run.o_op = oo; run.dec_wpc = w; run.var = v;
    }
    u64 tdiag(uint32_t w) const { return var.tdiag == 0 ? P.t_diag(w) : var.tdiag == 1 ? 20 + 10ull * w : (w == 1 ? 15 : 20 + 10ull * w); }
    const vector<u64>& done_of(uint32_t c) const { return c == LD ? ld_done : c == ST ? st_done : c == CP ? cp_done : c == DG ? dg_done : sr_done; }
    // latest completion time among the waits; `binding` = counter of that wait (NCOUNTERS if none), `bidx` = its value - 1
    u64 wait_time(const Wait* w, uint32_t n, uint32_t* binding = nullptr, uint32_t* bidx = nullptr) const {
        u64 t = 0; if (binding) *binding = NCOUNTERS;
        for (uint32_t k = 0; k < n; ++k) { const u64 x = done_of(w[k].counter)[w[k].value - 1]; if (x >= t) { t = x; if (binding) *binding = w[k].counter; if (bidx) *bidx = w[k].value - 1; } }
        return t;
    }
    // decode of a header item of queue q (0 MEMQ, 1 COMPQ, 2 DIAGQ): returns decode-done time; fetch_wait = cycles of the wait caused by instruction fetch
    u64 decode(int q, u64 words, u64 end_byte, u64& fetch_wait, u64& dec_cost) {
        u64& free_t = dec_free[q]; Ring& r = ring[q];
        const u64 avail = P.fetch_lat + cdiv(end_byte, 64), base = std::max(free_t, r.limit());
        fetch_wait = avail > base ? avail - base : 0; dec_cost = cdiv(words, wpc);
        const u64 done = std::max(base, avail) + dec_cost; free_t = done; return done;
    }
    void mem_instr(const MemInstr& m, u64 end_byte) {
        u64 fw, dc; const u64 dd = decode(0, m.words(), end_byte, fw, dc);
        if (P.mem_serial && m.op == MEM_PIVCHK && P.pivchk_beat > 0) {   // MemLoad reads and checks, MemStore writes back: both units busy for the segment
            const u64 disp = std::max({mem_disp, dd, wait_time(m.waits, m.nwait)}); mem_disp = disp; ring[0].push(disp);
            const u64 occ = o_op + u64(std::ceil(P.pivchk_beat * cdiv(m.n_vec, 16))), s1 = std::max(disp, ld_unit), s2 = std::max(s1, st_unit);
            ld_unit = s1 + occ; st_unit = s2 + occ; run.mem_busy += occ; run.hbm_read_bytes += u64(m.n_vec) * 4; mem_done = std::max(mem_done, st_unit); mem_issue_end = std::max(mem_issue_end, disp);
            return;
        }
        if (P.mem_serial && m.op != MEM_PIVCHK) {
            vector<u64>& sts = m.op == MEM_LOAD ? ld_starts : st_starts;
            const u64 disp = std::max({mem_disp, dd, wait_time(m.waits, m.nwait), sts.size() >= 8 ? sts[sts.size() - 8] : u64(0)}); mem_disp = disp; ring[0].push(disp);
            u64& unit = m.op == MEM_LOAD ? ld_unit : st_unit; const u64 st = std::max(disp, unit); sts.push_back(st); const u64 occ = (m.op == MEM_LOAD ? P.L_ld_fixed : P.L_st_fixed) + u64(std::ceil((m.op == MEM_LOAD ? P.ld_per_vec : P.st_per_vec) * m.n_vec));
            const int32_t of = m.op == MEM_LOAD ? P.ld_occ_fixed : P.st_occ_fixed; const double opv = m.op == MEM_STORE && P.st_occ_per_vec >= 0 ? P.st_occ_per_vec : P.occ_per_vec; const u64 busy = of >= 0 ? u64(of) + u64(std::ceil(opv * m.n_vec)) : occ, fin = st + occ;
            unit = st + busy; run.mem_busy += busy; mem_done = std::max(mem_done, fin); mem_issue_end = std::max(mem_issue_end, disp);
            if (m.op == MEM_LOAD) { ld_prev = std::max(ld_prev, fin); ld_done.push_back(ld_prev); run.hbm_read_bytes += u64(m.n_vec) * m.w * 4; }
            else { st_prev = std::max(st_prev, fin); st_done.push_back(st_prev); sr_prev = std::max(sr_prev, st + m.n_vec + P.L_pool); sr_done.push_back(sr_prev); }
            return;
        }
        const u64 start = std::max({mem_issue_end, dd, wait_time(m.waits, m.nwait)});
        ring[0].push(start);
        if (m.op == MEM_PIVCHK) {   // read the segment, check 16 pivots per beat, write it back; no counter, but the MEMQ END waits for its write responses
            const u64 bytes = u64(m.n_vec) * 4;
            const u64 occ = P.pivchk_beat > 0 ? o_op + u64(std::ceil(P.pivchk_beat * cdiv(m.n_vec, 16))) : o_op + xfer_cycles(P.rd_bw, bytes, bytes, P.freq_mhz) + xfer_cycles(P.wr_bw, bytes, bytes, P.freq_mhz);
            mem_issue_end = start + occ; run.mem_busy += occ; run.hbm_read_bytes += bytes;
            mem_done = std::max(mem_done, mem_issue_end + P.hbm_lat + (P.hbm_lat_write ? P.hbm_lat_write : P.hbm_lat));
            return;
        }
        const u64 bytes = u64(m.n_vec) * m.w * 4;
        const u64 xfer = std::max<u64>(m.n_vec, xfer_cycles(m.op == MEM_LOAD ? P.rd_bw : P.wr_bw, bytes, bytes, P.freq_mhz));   // pool side 1 vector / cycle, HBM side by the measured bandwidth
        const u64 occ = o_op + xfer; mem_issue_end = start + occ; run.mem_busy += occ;
        const u64 lat = m.op == MEM_LOAD ? P.hbm_lat : (P.hbm_lat_write ? P.hbm_lat_write : P.hbm_lat);
        u64& prev = m.op == MEM_LOAD ? ld_prev : st_prev; prev = std::max(prev, mem_issue_end + lat);
        (m.op == MEM_LOAD ? ld_done : st_done).push_back(prev); mem_done = std::max(mem_done, prev);
        if (m.op == MEM_STORE) { sr_prev = std::max(sr_prev, start + o_op + m.n_vec); sr_done.push_back(sr_prev); }   // the pool read-out ends after n_vec vectors
        if (m.op == MEM_LOAD) run.hbm_read_bytes += bytes;
    }
    // gap before an item starts on the array, attributed to the binding constraint
    void gap(u64 prev_end, u64 start, u64 waits_t, uint32_t binding, uint32_t bidx, u64 dd, u64 fw, u64 dc) {
        if (start <= prev_end) return; u64 g = start - prev_end;
        if (waits_t >= dd) {
            if (binding == CP) { run.b.drains += g; return; }       // ISA_v0.2: waiting for an earlier COMPQ write to land (explicit CP wait)
            if (binding != DG) { run.b.mem_wait += g; return; }
            // waiting for DIAG k: the part while DIAG k runs is the exposed diagonal unit; before it, what delayed DIAG k (its LD wait, its CP wait = updates landing / ring, or the unit)
            const u64 ds = dg_start[bidx], dpart = std::min(g, start - std::max(ds, prev_end)); run.b.factor_diag += dpart; g -= dpart;
            if (dg_bind[bidx] == LD) run.b.mem_wait += g; else if (dg_bind[bidx] == CP) run.b.drains += g; else run.b.factor_diag += g;
            return;
        }
        const u64 dcp = std::min(g, dc); run.b.decode_stall += dcp; g -= dcp;
        const u64 fp = std::min(g, fw); run.b.fetch_stall += fp; g -= fp; run.b.decode_stall += g;
    }
    // array work on group g during [start, end): every DIAG pool access on g that overlaps it costs the array one cycle (DIAG wins the port arbitration).
    // Returns the extra cycles; DIAG accesses that ended before `start` are dropped (the array was elsewhere).
    u64 port_conflict(uint32_t g, u64 start, u64 end) {
        auto& q = dacc[g]; u64 extra = 0;
        while (!q.empty() && q.front().de <= start) q.pop_front();
        while (!q.empty() && q.front().ds < end + extra) { extra += q.front().n; q.pop_front(); }
        run.b.diag_port += extra; return extra;
    }
    // ---- DIAG (DIAGQ): the diagonal unit; pipelined when Q and dw <= pipe_max_w (Q4), timed by dw when P ----
    void diag_instr(const DiagInstr& d, u64 end_byte) {
        u64 fw, dc; const u64 dd = decode(2, d.words(), end_byte, fw, dc);
        const uint32_t w_eff = var.pack_bd ? d.dw : d.w; const u64 td = tdiag(w_eff);
        uint32_t binding; const u64 wt = wait_time(d.waits, d.nwait, &binding);
        const u64 dfree = diag_free > P.T_diag_overlap ? diag_free - P.T_diag_overlap : 0, ds = std::max({dfree, dd, wt}), de = ds + td + P.O_diag;
        run.diag_busy += td + P.O_diag;
        if (wt > std::max(diag_free, dd)) { const u64 e = wt - std::max(diag_free, dd); if (binding == isa::CP) run.diag_wait_cp += e; else if (binding == isa::LD) run.diag_wait_ld += e; else run.diag_wait_other += e; }
        run.diag_end = std::max<u64>(run.diag_end, de);
        dg_start.push_back(ds); dg_bind.push_back(wt >= std::max(diag_free, dd) && wt > 0 ? uint8_t(binding) : uint8_t(NCOUNTERS));
        diag_free = (var.diag_pipe && (!var.pipe_max_w || w_eff <= var.pipe_max_w)) ? ds + std::max<u64>(1, w_eff) : de;
        ring[2].push(ds); dg_prev = std::max(dg_prev, de); dg_done.push_back(dg_prev);
        dacc[isa::pool_group(d.pool_addr)].push_back({ds, de, 2 * d.w});   // reads the w diagonal vectors, writes them back
    }
    // ---- TRSM (COMPQ): two write-mode arms on the array. ISA_v0.2: no implicit drain; a reader waits CP (the write has landed L_rmw after the last vector) ----
    void trsm(const TrsmInstr& t, u64 end_byte) {
        u64 fw, dc; const u64 dd = decode(1, t.words(), end_byte, fw, dc); uint32_t binding, bidx = 0; const u64 wt = wait_time(t.waits, t.nwait, &binding, &bidx);
        const u64 start = std::max({comp_end, dd, wt}); gap(comp_end, start, wt, binding, bidx, dd, fw, dc); ring[1].push(start);
        const u64 pan = u64(std::ceil((P.stream_cost + P.stream_cost_w * t.w) * (u64(t.R) + t.C))); u64 end = start + o_op + pan; run.b.o_op += o_op; run.b.o_op_trsm += o_op; run.b.factor_panel += pan;
        if (P.preload_serial) { end += 2ull * t.w; run.b.preload_stall += 2ull * t.w; run.b.preload_trsm += 2ull * t.w; }   // the w + w resident rows of the two arms, one per cycle, before their panels
        if (t.R + t.C) end += port_conflict(isa::pool_group(t.pool_addr), start + o_op, end);
        comp_end = end; cp_done.push_back(end + P.L_rmw);
    }
    // ---- APPLY_GROUP ----
    void group_begin(const GroupHeader& g, u64 end_byte) {
        u64 fw, dc; const u64 dd = decode(1, g.header_words(), end_byte, fw, dc); uint32_t binding, bidx = 0; const u64 wt = wait_time(g.waits, g.nwait, &binding, &bidx);
        const u64 start = std::max({comp_end, dd, wt}); gap(comp_end, start, wt, binding, bidx, dd, fw, dc); ring[1].push(start); run.b.o_op += o_op; run.b.o_op_group += o_op;
        g_start = start; cur_end = start + o_op; pl_done = 0; end1 = end2 = cur_end; prev_same = false; have_prev = false;
    }
    // one target record (arms[0] vertical, arms[1] horizontal); the SPEC 8 decode rule: the record occupies at least ceil(words / DEC_WPC) cycles, the excess over the inflow beats is decode stall
    void target(const Arm arms[2], uint32_t words, u64 end_byte, bool buffered) {   // buffered: the source is read from the source buffer (sb_en, ISA_v0.2)
        const u64 avail = P.fetch_lat + cdiv(end_byte, 64), dc = cdiv(words, wpc); u64 busy = 0;
        for (int ai = 0; ai < 2; ++ai) {
            if (!arms[ai].present) continue; const Arm& A = arms[ai]; const bool same = A.same && !buffered;
            const double rate = have_prev && prev_same ? P.preload_rate / 2 : P.preload_rate;
            const u64 pl_start = std::max({pl_done, end2, avail, g_start});
            const u64 pld = P.preload_serial ? std::max(cur_end, avail) + (u64)(A.P / P.preload_rate + 0.999999) : pl_start + (u64)(A.P / rate + 0.999999);   // serial: after the previous arm's last beat
            const u64 ready = std::max(cur_end, avail), start = std::max(ready, pld);
            run.b.fetch_stall += ready - cur_end; run.b.preload_stall += start - ready;
            const u64 inflow = (u64)std::ceil(A.n * std::max(P.stream_cost + P.stream_cost_w * A.ws, same ? P.same_group_cost : 0.0)), dur = inflow + P.O_tgt;
            run.b.apply_inflow += A.n; run.b.same_group_extra += inflow - A.n; run.b.o_op += P.O_tgt; run.b.o_tgt += P.O_tgt; busy += inflow;
            const u64 extra = port_conflict(A.tgt_group, start, start + dur);
            pl_done = pld; end2 = end1; end1 = start + dur + extra; cur_end = end1; prev_same = same; have_prev = true;
        }
        if (dc > busy) { run.b.decode_stall += dc - busy; cur_end += dc - busy; }
    }
    void group_end() { comp_end = cur_end; cp_done.push_back(cur_end + P.L_rmw); }
};

struct Shapes {
    vector<uint32_t> nvec, w, hbm; vector<uint32_t> at[2];
    Shapes() { at[0].assign(1 << 19, ~0u); at[1].assign(1 << 19, ~0u); }
    uint32_t find(uint32_t pool) const { return at[(pool >> 19) & 1][pool & 0x7FFFF]; }
};
struct DefArm { uint32_t o, ws, Pv, nv, Ph, nh, words, sf; uint32_t same, src_nvec; };   // sf: FACTOR ordinal of the source; same: same pool group in the stream
struct DefFactor { uint32_t w, R, C, dw; uint32_t nvec() const { return w + R + C; } };   // dw: largest diagonal block (DIAG word2)
}  // namespace

Result run(const uint32_t* mem, size_t mem_n, const uint32_t* comp, size_t comp_n, const uint32_t* diag, size_t diag_n, const Params& p, bool want_deferred, const uint32_t* tids, size_t n_tids) {
    Result res; vector<Timeline> tl;
    for (uint32_t o : p.O_op_sweep) for (uint32_t w : p.dec_wpc_sweep) tl.emplace_back(p, o, w, Variant());
    for (const Variant& v : p.variants) tl.emplace_back(p, p.base_O_op, p.base_dec_wpc, v);
    Shapes sh; vector<DefArm> darms; vector<DefFactor> dfac; vector<uint32_t> diag_dw;
    // lower bounds (see Result::lb_*): per shape (LOAD ordinal): LOAD done, updates landed, DIAG done, TRSM landed
    vector<u64> lb_ld, lb_upd, lb_dg, lb_cp; u64 lb_ldsum = 0, lb_stsum = 0; const u64 lb_oop = p.base_O_op;
    auto lb_shape = [&](uint32_t pool) -> int64_t { const uint32_t id = sh.find(pool); if (id == ~0u || id >= lb_ld.size()) { ++res.lb_unmatched; return -1; } return id; };
    size_t mi = 0, ci = 0, di = 0; u64 cnt[NCOUNTERS] = {0, 0, 0, 0, 0}; bool mem_end = false, comp_end = false, diag_end = false;
    auto fail = [&](const std::string& e) { res.error = e; };
    auto ready = [&](const Wait* w, uint32_t n) { for (uint32_t k = 0; k < n; ++k) if (cnt[w[k].counter] < w[k].value) return false; return true; };
    auto end_step = [&](const uint32_t* s, size_t n, size_t& pos, bool& ended, const char* q) -> int {
        uint32_t nw; Wait w[2]; if (int e = dec_end(s + pos, s + n, nw, w)) { fail(std::string(q) + " END: " + err_name(e)); return -1; }
        if (!ready(w, nw)) return 0; pos += 1 + nw; ended = true; return 1;
    };
    auto mem_step = [&]() -> int {   // 1 progressed, 0 blocked, -1 error
        if (mem_end) return 0;
        if (mi >= mem_n) { fail("MEMQ without END"); return -1; }
        if ((mem[mi] >> 28) == OP_END) { const int r = end_step(mem, mem_n, mi, mem_end, "MEMQ"); if (r == 1) res.mem_bytes = 4ull * mi; return r; }
        MemInstr m; int e = dec_mem(mem + mi, mem + mem_n, m); if (e) { fail(std::string("MEMQ word ") + std::to_string(mi) + ": " + err_name(e)); return -1; }
        if (!ready(m.waits, m.nwait)) return 0;
        const u64 eb = 4ull * (mi + m.words()); mi += m.words();
        for (auto& t : tl) t.mem_instr(m, eb);
        {   const u64 bytes = u64(m.n_vec) * (m.op == MEM_PIVCHK ? 1 : m.w) * 4, occ = lb_oop + (m.op == MEM_PIVCHK ? 2 * xfer_cycles(p.rd_bw, bytes, bytes, p.freq_mhz) : std::max<u64>(m.n_vec, xfer_cycles(m.op == MEM_LOAD ? p.rd_bw : p.wr_bw, bytes, bytes, p.freq_mhz)));
            if (p.mem_serial && m.op != MEM_PIVCHK) { (m.op == MEM_LOAD ? lb_ldsum : lb_stsum) += (m.op == MEM_LOAD ? p.L_ld_fixed : p.L_st_fixed) + u64(std::ceil((m.op == MEM_LOAD ? p.ld_per_vec : p.st_per_vec) * m.n_vec)); res.lb_mem = std::max(lb_ldsum, lb_stsum); }
            else res.lb_mem += occ;
            if (m.op == MEM_LOAD) { lb_ld.push_back(occ + p.hbm_lat); lb_upd.push_back(0); lb_dg.push_back(0); lb_cp.push_back(0); }
            else if (m.op == MEM_STORE) { const int64_t s = sh.find(m.pool_addr) == ~0u ? -1 : int64_t(sh.find(m.pool_addr));
                if (s >= 0 && size_t(s) < lb_ld.size()) res.lb_cpath = std::max(res.lb_cpath, std::max({lb_cp[s], lb_dg[s], lb_upd[s]}) + occ + (p.hbm_lat_write ? p.hbm_lat_write : p.hbm_lat)); else ++res.lb_unmatched; }
        }
        if (m.op == MEM_LOAD) {
            const uint32_t id = sh.nvec.size(); sh.nvec.push_back(m.n_vec); sh.w.push_back(m.w); sh.hbm.push_back(m.hbm_addr); sh.at[(m.pool_addr >> 19) & 1][m.pool_addr & 0x7FFFF] = id; ++cnt[LD]; ++res.loads;
        } else if (m.op == MEM_STORE) { ++cnt[ST]; ++cnt[SR]; ++res.stores; }
        else ++res.pivchks;
        return 1;
    };
    auto diag_step = [&]() -> int {
        if (diag_end) return 0;
        if (di >= diag_n) { fail("DIAGQ without END"); return -1; }
        if ((diag[di] >> 28) == OP_END) { const int r = end_step(diag, diag_n, di, diag_end, "DIAGQ"); if (r == 1) res.diag_bytes = 4ull * di; return r; }
        DiagInstr d; int e = dec_diag(diag + di, diag + diag_n, d); if (e) { fail(std::string("DIAGQ word ") + std::to_string(di) + ": " + err_name(e)); return -1; }
        if (!ready(d.waits, d.nwait)) return 0;
        const u64 eb = 4ull * (di + d.words()); di += d.words();
        for (auto& t : tl) t.diag_instr(d, eb);
        {   const u64 td = p.t_diag(d.w) + p.O_diag; res.lb_diag += td > p.T_diag_overlap ? td - p.T_diag_overlap : 1;
            const int64_t s = lb_shape(d.pool_addr); if (s >= 0) { lb_dg[s] = std::max(lb_ld[s], lb_upd[s]) + td; res.lb_cpath = std::max(res.lb_cpath, lb_dg[s]); } }
        diag_dw.push_back(d.dw); ++cnt[DG]; ++res.diags; return 1;
    };
    auto comp_step = [&]() -> int {   // one COMPQ instruction
        if (comp_end) return 0;
        if (ci >= comp_n) { fail("COMPQ without END"); return -1; }
        const uint32_t op = comp[ci] >> 28;
        if (op == OP_END) { const int r = end_step(comp, comp_n, ci, comp_end, "COMPQ"); if (r == 1) res.comp_bytes = 4ull * ci; return r; }
        if (op == COMP_TRSM) {
            TrsmInstr t; int e = dec_trsm(comp + ci, comp + comp_n, t); if (e) { fail(std::string("COMPQ word ") + std::to_string(ci) + ": " + err_name(e)); return -1; }
            if (!ready(t.waits, t.nwait)) return 0;
            const u64 eb = 4ull * (ci + t.words()); const size_t k = dfac.size();
            for (auto& x : tl) x.trsm(t, eb);
            {   const u64 d = lb_oop + (p.preload_serial ? 2ull * t.w : 0) + u64(std::ceil((p.stream_cost + p.stream_cost_w * t.w) * (u64(t.R) + t.C))); res.lb_array += d;
                const int64_t s = lb_shape(t.pool_addr); if (s >= 0) { lb_cp[s] = std::max(lb_dg[s], lb_upd[s]) + d + p.L_rmw; res.lb_cpath = std::max(res.lb_cpath, lb_cp[s]); } }
            dfac.push_back({t.w, t.R, t.C, k < diag_dw.size() ? diag_dw[k] : t.w});
            res.panel_macs += double(t.R + t.C) * t.w * t.w; ++res.factors; ++cnt[CP]; ci += t.words(); return 1;
        }
        if (op != COMP_APPLY) { fail(std::string("COMPQ word ") + std::to_string(ci) + ": illegal opcode"); return -1; }
        GroupHeader cg; int e = dec_group_header(comp + ci, comp + comp_n, cg); if (e) { fail(std::string("COMPQ word ") + std::to_string(ci) + ": " + err_name(e)); return -1; }
        if (!ready(cg.waits, cg.nwait)) return 0;
        const size_t hdr_end = ci + cg.header_words(); const u64 eb_h = 4ull * hdr_end; const uint32_t ws = cg.w_s, R_s = cg.n_col_vec - cg.w_s, src_nvec = cg.n_col_vec + cg.n_row_vec;
        for (auto& t : tl) t.group_begin(cg, eb_h);
        int64_t lb_s = lb_shape(cg.pool_s); u64 lb_t = (lb_s >= 0 ? lb_cp[lb_s] : 0) + lb_oop; res.lb_array += lb_oop;
        size_t j = hdr_end;
        for (uint32_t k = 0; k < cg.n_targets; ++k) {
            TargetRec tr; int e2 = dec_target(comp + j, comp + comp_n, tr); if (e2) { fail(std::string("COMPQ target: ") + err_name(e2)); return -1; }
            const uint32_t vpop = __builtin_popcount(tr.vmask), hpop = __builtin_popcount(tr.hmask);
            const uint32_t v_len = R_s - tr.vstream, hstream = tr.vres0 + vpop, h_len = cg.n_row_vec - hstream;
            const uint32_t tg = isa::pool_group(tr.o_col);
            Arm arms[2]; arms[0] = {tr.v_nw != 0, tr.same_group != 0, vpop, v_len, tg, ws}; arms[1] = {tr.h_nw != 0, tr.same_group != 0, hpop, h_len, tg, ws};
            const u64 eb = 4ull * (j + tr.words());
            const uint32_t o = tids ? (res.targets < n_tids ? tids[res.targets] : ~0u) : sh.find(tr.o_col);
            if (want_deferred) darms.push_back({o, ws, arms[0].present ? vpop : 0, arms[0].present ? v_len : 0, arms[1].present ? hpop : 0, arms[1].present ? h_len : 0, tr.words(), uint32_t(dfac.size() - 1), tr.same_group, src_nvec});
            for (auto& t : tl) t.target(arms, tr.words(), eb, cg.sb_en != 0);
            {   const int64_t o = lb_shape(tr.o_col); u64 st = o >= 0 ? std::max(lb_t, lb_ld[o]) : lb_t;
                for (int ai = 0; ai < 2; ++ai) if (arms[ai].present) { const bool same = arms[ai].same && cg.sb_en == 0;
                    const u64 d = (u64)(arms[ai].P / p.preload_rate + 0.999999) + (u64)std::ceil(arms[ai].n * std::max(p.stream_cost + p.stream_cost_w * ws, same ? p.same_group_cost : 0.0)) + p.O_tgt; res.lb_array += d; st += d; }
                lb_t = st; if (o >= 0) lb_upd[o] = std::max(lb_upd[o], st + p.L_rmw); }
            for (int ai = 0; ai < 2; ++ai) if (arms[ai].present) {
                ++res.arms; res.inflow_beats += arms[ai].n; if (arms[ai].same) res.same_group_beats += arms[ai].n; res.preload_vectors += arms[ai].P; res.update_macs += double(arms[ai].n) * arms[ai].P * ws;
                static const uint32_t th[3] = {4096, 16384, 65536};
                for (int q = 0; q < 3; ++q) if (src_nvec <= th[q]) { res.inflow_by_src[q] += arms[ai].n; if (arms[ai].same) res.same_by_src[q] += arms[ai].n; }
            }
            ++res.targets; j += tr.words();
        }
        for (auto& t : tl) t.group_end();
        ++res.groups; ++cnt[CP]; ci = j; return 1;
    };
    // ---- driver: MEMQ and DIAGQ as far as their waits allow (so that every DIAG is known before the array work it overlaps), then one COMPQ instruction.
    //      The order only guarantees that the dependences are computed; the times do not depend on it. ----
    while (!(mem_end && comp_end && diag_end)) {
        bool progressed = false; int r;
        for (;;) {
            bool any = false;
            while ((r = mem_step()) == 1) any = true; if (r < 0) return res;
            while ((r = diag_step()) == 1) any = true; if (r < 0) return res;
            if (!any) break; progressed = true;
        }
        if ((r = comp_step()) == 1) progressed = true; if (r < 0) return res;
        if (!progressed) { fail("deadlock in the cycle model's abstract execution"); return res; }
    }
    for (auto& t : tl) {
        Run r = t.run; r.comp_end = t.comp_end; r.mem_end = t.mem_done;
        u64 end = std::max(t.comp_end, t.mem_done); if (!t.cp_done.empty()) end = std::max(end, t.cp_done.back()); if (!t.dg_done.empty()) end = std::max(end, t.dg_done.back());
        r.b.tail = end - t.comp_end; r.b.total = end;
        if (r.b.sum() != end) { res.error = "breakdown does not add up: " + std::to_string(r.b.sum()) + " vs " + std::to_string(end) + " (" + t.var.label() + ")"; return res; }
        res.early.push_back(r);
    }
    res.ok = true;
    if (!want_deferred) return res;
    // =============== all-deferred estimate ===============
    // Sources are not kept in the pool: for each target o (in factor order) its arms read the source's resident and inflow vectors from HBM, source ascending.
    // The target is loaded once, updated by all its arms, factored, stored. The HBM read channel is one serial resource (LOADs and source reads share it).
    const size_t F = dfac.size(); vector<u64> arm_ptr(F + 1, 0); vector<uint32_t> arm_f(darms.size());
    for (size_t a = 0; a < darms.size(); ++a) { arm_f[a] = tids ? (darms[a].o < F ? darms[a].o : ~0u) : ~0u; if (arm_f[a] == ~0u) { res.error = "deferred mode needs target_ids.bin"; res.ok = false; return res; } ++arm_ptr[arm_f[a] + 1]; }
    for (size_t f = 0; f < F; ++f) arm_ptr[f + 1] += arm_ptr[f];
    vector<uint32_t> order(darms.size()); { vector<u64> pos(arm_ptr.begin(), arm_ptr.end() - 1); for (size_t a = 0; a < darms.size(); ++a) order[pos[arm_f[a]]++] = a; }
    vector<uint32_t> windows = {p.defer_window}; if (p.defer_window != 1) windows.push_back(1);
    for (uint32_t W : windows) for (uint32_t oo : p.O_op_sweep) for (uint32_t wpc : p.dec_wpc_sweep) {
        Run r; r.o_op = oo; r.dec_wpc = wpc; r.window = W; Breakdown& b = r.b;
        u64 comp_e = 0, mem_issue = 0, mem_done_t = 0, ld_prev2 = 0, st_prev2 = 0, hbm_free = 0, prev_arm_start = 0, pl_done = 0, end1 = 0, end2 = 0, resident = 0;
        vector<u64> ld_d(F), st_d(F), cp_d(F); vector<u64> res_hist;
        auto store = [&](size_t g) {
            const u64 start = std::max(mem_issue, cp_d[g]); const u64 occ = oo + dfac[g].nvec();
            mem_issue = start + occ; r.mem_busy += occ; st_prev2 = std::max(st_prev2, mem_issue + p.hbm_lat); st_d[g] = st_prev2; mem_done_t = std::max(mem_done_t, st_prev2); resident -= dfac[g].nvec();
        };
        for (size_t f = 0; f < F; ++f) {
            if (f >= W) store(f - W);
            {   // LOAD of shape f
                const u64 nv = dfac[f].nvec(), bursts = cdiv(nv * dfac[f].w * 4, 64);
                u64 earliest = std::max(mem_issue, hbm_free); if (f >= W) earliest = std::max(earliest, st_d[f - W]);
                const u64 occ = oo + nv; mem_issue = earliest + occ; r.mem_busy += occ; hbm_free = earliest + bursts; r.hbm_read_bytes += nv * dfac[f].w * 4;
                ld_prev2 = std::max(ld_prev2, mem_issue + p.hbm_lat); ld_d[f] = ld_prev2; mem_done_t = std::max(mem_done_t, ld_prev2);
                resident += nv; r.onchip_peak_addrs = std::max(r.onchip_peak_addrs, resident);
            }
            u64 cur = comp_e; bool started = false; const u64 first_wait = ld_d[f]; const bool has_arms = arm_ptr[f + 1] > arm_ptr[f];
            u64 dec_pending = 0;   // SPEC decode rule: a target record occupies at least ceil(words / DEC_WPC) cycles; the excess over its inflow beats is stall
            for (u64 q = arm_ptr[f]; q < arm_ptr[f + 1]; ++q) {
                const DefArm& A = darms[order[q]]; const u64 dc = cdiv(A.words, wpc); u64 busy = 0;
                for (int ai = 0; ai < 2; ++ai) {
                    const uint32_t Pn = ai ? A.Ph : A.Pv, n = ai ? A.nh : A.nv; if (!n) continue;
                    const u64 rb = cdiv(u64(Pn) * A.ws * 4, 64), ib = cdiv(u64(n) * A.ws * 4, 64); r.hbm_read_bytes += u64(Pn + n) * A.ws * 4;
                    const u64 req = std::max(hbm_free, prev_arm_start); hbm_free = req + rb + ib;
                    const u64 res_ready = req + p.hbm_lat + rb, in_first = req + p.hbm_lat + rb + 1, in_all = req + p.hbm_lat + rb + ib;
                    const u64 pld = std::max(res_ready, std::max(pl_done, end2)) + (u64)(Pn / p.preload_rate + 0.999999);
                    u64 ready = cur; if (!started) ready = std::max(ready, first_wait);
                    if (!started && first_wait > cur) b.mem_wait += first_wait - cur;
                    const u64 start = std::max({ready, pld, in_first});
                    // the exposed wait for source data: first the data arrival (HBM), then moving the resident vectors into M
                    if (start > ready) { const u64 e = start - ready, data_part = std::max(res_ready, in_first) > ready ? std::min(e, std::max(res_ready, in_first) - ready) : 0; b.hbm_stall += data_part; b.preload_stall += e - data_part; }
                    const u64 end = std::max(start + n + p.O_tgt, in_all);
                    b.apply_inflow += n; b.o_op += p.O_tgt; busy += n; if (end > start + n + p.O_tgt) b.hbm_stall += end - (start + n + p.O_tgt);
                    pl_done = pld; end2 = end1; end1 = end; prev_arm_start = start; cur = end; started = true;
                }
                if (dc > busy) { b.decode_stall += dc - busy; cur += dc - busy; }
            }
            (void)dec_pending;
            if (!started && first_wait > cur) { b.mem_wait += first_wait - cur; cur = first_wait; }
            const u64 td = p.t_diag(dfac[f].w); const u64 ops = oo * (has_arms ? 2 : 1);
            b.o_op += ops; b.drains += 2ull * p.drain; b.factor_diag += td; b.factor_panel += u64(dfac[f].R) + dfac[f].C;
            comp_e = cur + ops + 2ull * p.drain + td + dfac[f].R + dfac[f].C; cp_d[f] = comp_e;
        }
        for (size_t g = F > W ? F - W : 0; g < F; ++g) store(g);
        r.comp_end = comp_e; r.mem_end = mem_done_t; b.tail = std::max(comp_e, mem_done_t) - comp_e; b.total = b.sum();
        if (b.total != std::max(comp_e, mem_done_t)) { res.error = "deferred breakdown does not add up"; res.ok = false; return res; }
        res.deferred.push_back(r);
    }
    // =============== all-deferred with a request-level read channel (H2) ===============
    // MemEngine issues the source-segment reads of a target record (resident vectors, then inflow vectors, each split into 4 KB requests) at most N records
    // ahead of the record being computed (a request of record j may be issued once record j - N has started), with at most M 4 KB requests in flight.
    // One request is issued per cycle; data returns hbm_lat cycles after issue on one 64-byte-per-cycle read data channel, in issue order.
    // Target LOADs go through the same channel (in MEMQ order, before the reads of their records). Everything else is as in the deferred model above.
    for (uint32_t W : windows) for (uint32_t N : p.prefetch_depths) for (uint32_t M : p.inflight_limits) {
        const uint32_t oo = p.base_O_op, wpc = p.base_dec_wpc;
        Run r; r.o_op = oo; r.dec_wpc = wpc; r.window = W; r.prefetch = N; r.inflight = M; Breakdown& b = r.b;
        u64 comp_e = 0, mem_issue = 0, mem_done_t = 0, st_prev2 = 0, pl_done = 0, end1 = 0, end2 = 0, resident = 0;
        u64 last_issue = 0, data_free = 0; vector<u64> inflight_done(M, 0); u64 nreq = 0;
        vector<u64> st_d(F), cp_d(F), rec_start; rec_start.reserve(darms.size());
        // issue `bursts` 64-byte bursts as 4 KB requests no earlier than `allowed`; returns {data start of the first, data end of the last}
        auto read = [&](u64 bursts, u64 allowed) {
            u64 first_start = 0, last_end = 0;
            for (u64 done = 0; done < bursts; ) {
                const u64 nb = std::min<u64>(64, bursts - done);
                const u64 issue = std::max({last_issue + (nreq ? 1 : 0), allowed, inflight_done[nreq % M]});
                const u64 ds = std::max(issue + p.hbm_lat, data_free), de = ds + xfer_cycles(p.rd_bw, 4096, nb * 64, p.freq_mhz);
                last_issue = issue; data_free = de; inflight_done[nreq % M] = de; ++nreq;
                if (!done) first_start = ds; last_end = de; done += nb;
            }
            return std::make_pair(first_start, last_end);
        };
        auto store = [&](size_t g) {
            const u64 start = std::max(mem_issue, cp_d[g]); const u64 occ = oo + dfac[g].nvec();
            mem_issue = start + occ; r.mem_busy += occ; st_prev2 = std::max(st_prev2, mem_issue + p.hbm_lat); st_d[g] = st_prev2; mem_done_t = std::max(mem_done_t, st_prev2); resident -= dfac[g].nvec();
        };
        for (size_t f = 0; f < F; ++f) {
            if (f >= W) store(f - W);
            const u64 nv = dfac[f].nvec(); const u64 allowed_ld = (f >= W ? st_d[f - W] : 0);
            const u64 ld_done = read(cdiv(nv * dfac[f].w * 4, 64), std::max(allowed_ld, rec_start.size() >= N ? rec_start[rec_start.size() - N] : 0)).second;
            r.hbm_read_bytes += nv * dfac[f].w * 4; r.mem_busy += oo + nv; mem_done_t = std::max(mem_done_t, ld_done);
            resident += nv; r.onchip_peak_addrs = std::max(r.onchip_peak_addrs, resident);
            u64 cur = comp_e; bool started = false; const bool has_arms = arm_ptr[f + 1] > arm_ptr[f];
            for (u64 q = arm_ptr[f]; q < arm_ptr[f + 1]; ++q) {
                const DefArm& A = darms[order[q]]; const u64 dc = cdiv(A.words, wpc); u64 busy = 0;
                const size_t j = rec_start.size(); const u64 allowed = j >= N ? rec_start[j - N] : 0; bool rec_started = false;
                for (int ai = 0; ai < 2; ++ai) {
                    const uint32_t Pn = ai ? A.Ph : A.Pv, n = ai ? A.nh : A.nv; if (!n) continue;
                    r.hbm_read_bytes += u64(Pn + n) * A.ws * 4;
                    const auto rr = read(cdiv(u64(Pn) * A.ws * 4, 64), allowed); const auto ri = read(cdiv(u64(n) * A.ws * 4, 64), allowed);
                    const u64 res_ready = Pn ? rr.second : 0, in_first = ri.first + 1, in_all = ri.second;
                    const u64 pld = std::max(res_ready, std::max(pl_done, end2)) + (u64)(Pn / p.preload_rate + 0.999999);
                    u64 ready = cur; if (!started) ready = std::max(ready, ld_done);
                    if (!started && ld_done > cur) b.mem_wait += ld_done - cur;
                    const u64 start = std::max({ready, pld, in_first});
                    if (start > ready) { const u64 e = start - ready, data_part = std::max(res_ready, in_first) > ready ? std::min(e, std::max(res_ready, in_first) - ready) : 0; b.hbm_stall += data_part; b.preload_stall += e - data_part; }
                    const u64 end = std::max(start + n + p.O_tgt, in_all);
                    b.apply_inflow += n; b.o_op += p.O_tgt; busy += n; if (end > start + n + p.O_tgt) b.hbm_stall += end - (start + n + p.O_tgt);
                    if (!rec_started) { rec_start.push_back(start); rec_started = true; }
                    pl_done = pld; end2 = end1; end1 = end; cur = end; started = true;
                }
                if (!rec_started) rec_start.push_back(cur);
                if (dc > busy) { b.decode_stall += dc - busy; cur += dc - busy; }
            }
            if (!started && ld_done > cur) { b.mem_wait += ld_done - cur; cur = ld_done; }
            const u64 td = p.t_diag(dfac[f].w); const u64 ops = oo * (has_arms ? 2 : 1);
            b.o_op += ops; b.drains += 2ull * p.drain; b.factor_diag += td; b.factor_panel += u64(dfac[f].R) + dfac[f].C;
            comp_e = cur + ops + 2ull * p.drain + td + dfac[f].R + dfac[f].C; cp_d[f] = comp_e;
        }
        for (size_t g = F > W ? F - W : 0; g < F; ++g) store(g);
        r.comp_end = comp_e; r.mem_end = mem_done_t; b.tail = std::max(comp_e, mem_done_t) - comp_e; b.total = b.sum();
        if (b.total != std::max(comp_e, mem_done_t)) { res.error = "deferred (H2) breakdown does not add up"; res.ok = false; return res; }
        res.deferred.push_back(r);
    }
    // =============== H3: deferred mode with the diagonal-unit switches of a Variant and the source-availability rule ===============
    // As H2 (request-level read channel, prefetch depth N, in-flight limit M, window W), plus:
    //  * a source that is still resident in the window (f - sf < W) is read from the pool (no HBM traffic, available once it is factored);
    //    otherwise its vectors can be read from HBM only after its STORE has completed;
    //  * T_diag / drains / diagonal-unit independence / pipelining / packed block-diagonal timing follow the Variant;
    //  * with an independent diagonal unit, FACTOR(f)'s diagonal stage runs on its own unit; its panel stage enters the array at the first arm boundary
    //    after the diagonal stage has finished (or earlier when an arm needs f, or before the next FACTOR / STORE that needs f).
    // No same-group halving (sources come from HBM or from a resident shape of the other group is not modelled: halving ignored).
    for (const Variant& V : p.deferred_variants) for (uint32_t W : windows) for (uint32_t N : p.prefetch_depths) for (uint32_t M : p.inflight_limits) {
        const uint32_t oo = p.base_O_op, wpc = p.base_dec_wpc;
        Run r; r.o_op = oo; r.dec_wpc = wpc; r.window = W; r.prefetch = N; r.inflight = M; r.var = V; r.h3 = true; Breakdown& b = r.b;
        auto tdiag = [&](uint32_t w) -> u64 { return V.tdiag == 0 ? p.t_diag(w) : V.tdiag == 1 ? 20 + 10ull * w : (w == 1 ? 15 : 20 + 10ull * w); };
        u64 comp_e = 0, mem_issue = 0, mem_done_t = 0, st_prev2 = 0, pl_done = 0, end1 = 0, end2 = 0, resident = 0, diag_free = 0;
        u64 last_issue = 0, data_free = 0; vector<u64> inflight_done(M, 0); u64 nreq = 0;
        vector<u64> st_d(F, ~0ull), cp_d(F, ~0ull), rec_start; rec_start.reserve(darms.size());
        struct Pending { bool on = false; size_t f = 0; u64 de = 0, td = 0, len = 0, post = 0; } pend;
        u64 cur = 0;
        auto flush = [&](bool force, u64 at) {      // place the pending panel stage on the array
            if (!pend.on) return;
            if (!force && pend.de > at) return;
            if (pend.de > cur) { const u64 e = pend.de - cur, dpart = std::min(e, pend.td); b.factor_diag += dpart; b.drains += e - dpart; cur = pend.de; }
            b.o_op += oo; b.factor_panel += pend.len; b.drains += pend.post; cur += oo + pend.len + pend.post; cp_d[pend.f] = cur; pend.on = false;
        };
        auto read = [&](u64 bursts, u64 allowed) {
            u64 first_start = 0, last_end = 0;
            for (u64 done = 0; done < bursts; ) {
                const u64 nb = std::min<u64>(64, bursts - done);
                const u64 issue = std::max({last_issue + (nreq ? 1 : 0), allowed, inflight_done[nreq % M]});
                const u64 ds = std::max(issue + p.hbm_lat, data_free), de = ds + xfer_cycles(p.rd_bw, 4096, nb * 64, p.freq_mhz);
                last_issue = issue; data_free = de; inflight_done[nreq % M] = de; ++nreq;
                if (!done) first_start = ds; last_end = de; done += nb;
            }
            return std::make_pair(first_start, last_end);
        };
        auto store = [&](size_t g) {
            if (pend.on && pend.f == g) flush(true, 0);
            const u64 start = std::max(mem_issue, cp_d[g]); const u64 occ = oo + dfac[g].nvec();
            mem_issue = start + occ; r.mem_busy += occ; st_prev2 = std::max(st_prev2, mem_issue + p.hbm_lat); st_d[g] = st_prev2; mem_done_t = std::max(mem_done_t, st_prev2); resident -= dfac[g].nvec();
        };
        for (size_t f = 0; f < F; ++f) {
            if (f >= W) store(f - W);
            const u64 nv = dfac[f].nvec(); r.max_shape_addrs = std::max<u64>(r.max_shape_addrs, nv);
            const u64 allowed_ld = (f >= W ? st_d[f - W] : 0);
            const u64 ld_done = read(cdiv(nv * dfac[f].w * 4, 64), std::max(allowed_ld, rec_start.size() >= N ? rec_start[rec_start.size() - N] : 0)).second;
            r.hbm_read_bytes += nv * dfac[f].w * 4; r.mem_busy += oo + nv; mem_done_t = std::max(mem_done_t, ld_done);
            resident += nv; r.onchip_peak_addrs = std::max(r.onchip_peak_addrs, resident);
            bool started = false; const bool has_arms = arm_ptr[f + 1] > arm_ptr[f]; u64 last_upd = 0;
            for (u64 q = arm_ptr[f]; q < arm_ptr[f + 1]; ++q) {
                const DefArm& A = darms[order[q]]; const u64 dc = cdiv(A.words, wpc); u64 busy = 0;
                const size_t j = rec_start.size(); const u64 allowed = j >= N ? rec_start[j - N] : 0; bool rec_started = false;
                const bool from_pool = A.sf < f && f - A.sf < W;
                if (pend.on && pend.f == A.sf) flush(true, 0);       // the arm needs the pending FACTOR
                for (int ai = 0; ai < 2; ++ai) {
                    const uint32_t Pn = ai ? A.Ph : A.Pv, n = ai ? A.nh : A.nv; if (!n) continue;
                    flush(false, cur);
                    u64 res_ready, in_first, in_all;
                    if (from_pool) { res_ready = cp_d[A.sf]; in_first = cp_d[A.sf] + 1; in_all = 0; }
                    else {
                        r.hbm_read_bytes += u64(Pn + n) * A.ws * 4;
                        const u64 al = std::max(allowed, st_d[A.sf] == ~0ull ? 0 : st_d[A.sf]);
                        const auto rr = read(cdiv(u64(Pn) * A.ws * 4, 64), al); const auto ri = read(cdiv(u64(n) * A.ws * 4, 64), al);
                        res_ready = Pn ? rr.second : 0; in_first = ri.first + 1; in_all = ri.second;
                    }
                    const u64 pld = std::max(res_ready, std::max(pl_done, end2)) + (u64)(Pn / p.preload_rate + 0.999999);
                    u64 ready = cur; if (!started) { if (ld_done > cur) b.mem_wait += ld_done - cur; ready = std::max(ready, ld_done); }
                    const u64 start = std::max({ready, pld, in_first});
                    if (start > ready) { const u64 e = start - ready, data_part = std::max(res_ready, in_first) > ready ? std::min(e, std::max(res_ready, in_first) - ready) : 0; b.hbm_stall += data_part; b.preload_stall += e - data_part; }
                    const u64 end = std::max(start + n + p.O_tgt, in_all);
                    b.apply_inflow += n; b.o_op += p.O_tgt; busy += n; if (end > start + n + p.O_tgt) b.hbm_stall += end - (start + n + p.O_tgt);
                    if (!rec_started) { rec_start.push_back(start); rec_started = true; }
                    pl_done = pld; end2 = end1; end1 = end; cur = end; started = true; last_upd = end;
                }
                if (!rec_started) rec_start.push_back(cur);
                if (dc > busy) { b.decode_stall += dc - busy; cur += dc - busy; }
            }
            flush(true, 0);                                         // the previous FACTOR must be complete before this one starts
            if (!started && ld_done > cur) { b.mem_wait += ld_done - cur; cur = ld_done; }
            const uint32_t w_eff = V.pack_bd ? dfac[f].dw : dfac[f].w; const u64 td = tdiag(w_eff);
            const u64 len = u64(dfac[f].R) + dfac[f].C, post = V.drain == 0 ? p.drain : (len ? p.L_rmw : 0);
            const u64 ops = oo * (has_arms ? 1 : 0);
            b.o_op += ops; cur += ops;
            if (!V.diag_indep) {
                const u64 pre = V.drain == 0 ? p.drain : (last_upd && last_upd + p.L_rmw > cur ? last_upd + p.L_rmw - cur : 0);
                b.o_op += oo; b.drains += pre + post; b.factor_diag += td; b.factor_panel += len;
                cur += oo + pre + td + len + post; cp_d[f] = cur;
            } else {
                const u64 gate = std::max(last_upd ? last_upd + (V.drain == 0 ? p.drain : p.L_rmw) : 0, ld_done);
                const u64 ds = std::max(diag_free, gate), de = ds + td; diag_free = (V.diag_pipe && (!V.pipe_max_w || w_eff <= V.pipe_max_w)) ? ds + std::max<u64>(1, w_eff) : de;
                pend.on = true; pend.f = f; pend.de = de; pend.td = td; pend.len = len; pend.post = post;
                if (!len && !(f + 1 < F && arm_ptr[f + 2] > arm_ptr[f + 1])) { /* nothing on the array: completes at de */ }
            }
            comp_e = cur;
        }
        flush(true, 0); comp_e = cur;
        for (size_t g = F > W ? F - W : 0; g < F; ++g) store(g);
        r.comp_end = comp_e; r.mem_end = mem_done_t; b.tail = std::max(comp_e, mem_done_t) - comp_e; b.total = b.sum();
        if (b.total != std::max(comp_e, mem_done_t)) { res.error = "deferred (H3) breakdown does not add up: " + std::to_string(b.total) + " vs " + std::to_string(std::max(comp_e, mem_done_t)); res.ok = false; return res; }
        res.deferred.push_back(r);
    }
    // =============== hybrid early / deferred estimate (M2 direction, 2026-11-30) ===============
    // Owner selection: with every owner early, owner o occupies its addresses from its first use (the first APPLY_GROUP that updates it, else its FACTOR) to its
    // last use (its own APPLY_GROUP if it has early targets, else its FACTOR). A deferred owner receives all its updates just before its FACTOR (sources read
    // from HBM), so it lives only from its FACTOR on; a source whose targets are all deferred is released after its FACTOR. Owners are deferred in decreasing
    // order of (addresses x lifetime with everything early) until the address peak is <= pool_addrs (binary search on the count; fragmentation not modelled).
    // Timing: one sequential timeline in COMP order: [deferred arms of t] FACTOR(t) [early arms of APPLY_GROUP(t)]; early arms read the pool (same-group halving
    // and the source buffer as in the early model); deferred arms and every LOAD use the request-level read channel of H2/H3 (prefetch depth N records,
    // in-flight M 4 KB requests); a deferred arm's source can be read from HBM only after the source's STORE (issued after its last use) has completed.
    if (!p.hybrid_variants.empty()) {
        const size_t E = darms.size();
        vector<u64> nvec(F); for (size_t f = 0; f < F; ++f) nvec[f] = dfac[f].nvec();
        vector<uint32_t> first_src(F, ~0u); vector<char> has_tgt(F, 0);
        for (const DefArm& A : darms) { if (A.sf < first_src[A.o]) first_src[A.o] = A.sf; has_tgt[A.sf] = 1; }
        // lifetimes in event units: FACTOR(t) = 2t, APPLY_GROUP(t) = 2t + 1
        auto peak_for = [&](const vector<char>& def, u64* maxs) {
            vector<char> early_tgt(F, 0); for (const DefArm& A : darms) if (!def[A.o]) early_tgt[A.sf] = 1;
            vector<int64_t> diff(2 * F + 3, 0); u64 mx = 0;
            for (size_t o = 0; o < F; ++o) {
                const u64 fu = (!def[o] && first_src[o] != ~0u) ? 2ull * first_src[o] + 1 : 2ull * o;
                const u64 lu = early_tgt[o] ? 2ull * o + 1 : 2ull * o;
                diff[fu] += nvec[o]; diff[lu + 1] -= nvec[o]; mx = std::max(mx, nvec[o]);
            }
            if (maxs) *maxs = mx;
            int64_t cur = 0, best = 0; for (size_t t = 0; t < diff.size(); ++t) { cur += diff[t]; best = std::max(best, cur); }
            return (u64)best;
        };
        vector<char> none(F, 0); u64 max_shape = 0; const u64 peak0 = peak_for(none, &max_shape);
        vector<uint32_t> cand(F); for (size_t o = 0; o < F; ++o) cand[o] = o;
        {
            vector<u64> score(F);
            for (size_t o = 0; o < F; ++o) { const u64 fu = first_src[o] != ~0u ? 2ull * first_src[o] + 1 : 2ull * o, lu = has_tgt[o] ? 2ull * o + 1 : 2ull * o; score[o] = nvec[o] * (lu - fu + 1); }
            std::stable_sort(cand.begin(), cand.end(), [&](uint32_t a, uint32_t b) { return score[a] > score[b]; });
        }
        auto def_k = [&](size_t k) { vector<char> d(F, 0); for (size_t i = 0; i < k; ++i) d[cand[i]] = 1; return d; };
        size_t lo = 0, hi = F;
        if (peak0 > p.pool_addrs) { while (lo < hi) { const size_t mid = (lo + hi) / 2; if (peak_for(def_k(mid), nullptr) <= p.pool_addrs) hi = mid; else lo = mid + 1; } } else hi = 0;
        const size_t K = hi; const vector<char> def = def_k(K); const u64 peakK = peak_for(def, nullptr);
        const uint32_t N = p.prefetch_depths.empty() ? 16 : *std::max_element(p.prefetch_depths.begin(), p.prefetch_depths.end());
        const uint32_t M = p.inflight_limits.empty() ? 64 : *std::max_element(p.inflight_limits.begin(), p.inflight_limits.end());
        bool ok_sum = true;
        auto simulate = [&](const Variant& V, const vector<char>& def) {
            // per owner: deferred arms (in source order) and, per source, its early arms (in target order = stream order)
        vector<u64> dptr(F + 1, 0), eptr(F + 1, 0); vector<uint32_t> dlist, elist;
        for (size_t a = 0; a < E; ++a) { if (def[darms[a].o]) ++dptr[darms[a].o + 1]; else ++eptr[darms[a].sf + 1]; }
        for (size_t f = 0; f < F; ++f) { dptr[f + 1] += dptr[f]; eptr[f + 1] += eptr[f]; }
        dlist.resize(dptr[F]); elist.resize(eptr[F]);
        { vector<u64> dp(dptr.begin(), dptr.end() - 1), ep(eptr.begin(), eptr.end() - 1);
          for (size_t a = 0; a < E; ++a) { if (def[darms[a].o]) dlist[dp[darms[a].o]++] = a; else elist[ep[darms[a].sf]++] = a; } }
        vector<char> early_tgt(F, 0); for (const DefArm& A : darms) if (!def[A.o]) early_tgt[A.sf] = 1;
            Run r; r.var = V; r.prefetch = N; r.inflight = M; Breakdown& b = r.b;
            auto tdiag = [&](uint32_t w) -> u64 { return V.tdiag == 0 ? p.t_diag(w) : V.tdiag == 1 ? 20 + 10ull * w : (w == 1 ? 15 : 20 + 10ull * w); };
            u64 cur = 0, last_issue = 0, data_free = 0, nreq = 0, mem_w = 0, pl_done = 0, end1 = 0, end2 = 0, diag_free = 0; bool prev_same = false, have_prev = false;
            vector<u64> inflight(M, 0), cp(F, 0), st(F, ~0ull), loaded(F, 0), rec_start; vector<char> isloaded(F, 0); rec_start.reserve(E + F);
            vector<u64> last_upd(F, 0);
            struct Pend { bool on = false; size_t f = 0; u64 de = 0, td = 0, len = 0, post = 0; } pend;
            auto read = [&](u64 bursts, u64 allowed) {
                u64 fs = 0, le = 0;
                for (u64 done = 0; done < bursts; ) { const u64 nb = std::min<u64>(64, bursts - done);
                    const u64 issue = std::max({last_issue + (nreq ? 1 : 0), allowed, inflight[nreq % M]}); const u64 ds = std::max(issue + p.hbm_lat, data_free), de = ds + xfer_cycles(p.rd_bw, 4096, nb * 64, p.freq_mhz);
                    last_issue = issue; data_free = de; inflight[nreq % M] = de; ++nreq; if (!done) fs = ds; le = de; done += nb; }
                return std::make_pair(fs, le);
            };
            auto allowed_now = [&]() { const size_t j = rec_start.size(); return j >= N ? rec_start[j - N] : (u64)0; };
            auto ensure_loaded = [&](size_t y) { if (!isloaded[y]) { isloaded[y] = 1; const u64 by = nvec[y] * dfac[y].w * 4; r.hbm_read_bytes += by; loaded[y] = read(cdiv(by, 64), allowed_now()).second; } return loaded[y]; };
            auto store = [&](size_t g) { const u64 s0 = std::max(mem_w, cp[g]); mem_w = s0 + nvec[g]; st[g] = mem_w + p.hbm_lat; };
            auto flush = [&](bool force, u64 at) {
                if (!pend.on || (!force && pend.de > at)) return;
                if (pend.de > cur) { const u64 e = pend.de - cur, dp_ = std::min(e, pend.td); b.factor_diag += dp_; b.drains += e - dp_; cur = pend.de; }
                b.factor_panel += pend.len; b.drains += pend.post; cur += pend.len + pend.post; cp[pend.f] = cur; pend.on = false;
                if (!early_tgt[pend.f]) store(pend.f);
            };
            auto arm = [&](const DefArm& A, int ai, bool hbm_src, size_t o) {
                const uint32_t Pn = ai ? A.Ph : A.Pv, n = ai ? A.nh : A.nv; if (!n) return false;
                flush(false, cur);
                const u64 ld = ensure_loaded(o); u64 ready = cur; if (ld > cur) { b.mem_wait += ld - cur; ready = ld; }
                u64 res_ready = 0, in_first = 0, in_all = 0; bool same = false;
                if (hbm_src) { const u64 al = std::max(allowed_now(), st[A.sf] == ~0ull ? cp[A.sf] : st[A.sf]); r.hbm_read_bytes += u64(Pn + n) * A.ws * 4;
                    const auto rr = read(cdiv(u64(Pn) * A.ws * 4, 64), al); const auto ri = read(cdiv(u64(n) * A.ws * 4, 64), al); res_ready = Pn ? rr.second : 0; in_first = ri.first + 1; in_all = ri.second; }
                else same = A.same && !(V.src_buffer && A.src_nvec <= V.src_buffer);
                const double rate = (have_prev && prev_same) ? p.preload_rate / 2 : p.preload_rate;
                const u64 pld = std::max(res_ready, std::max(pl_done, end2)) + (u64)(Pn / rate + 0.999999);
                const u64 start = std::max({ready, pld, in_first});
                if (start > ready) { const u64 e = start - ready, dp_ = std::max(res_ready, in_first) > ready ? std::min(e, std::max(res_ready, in_first) - ready) : 0; b.hbm_stall += dp_; b.preload_stall += e - dp_; }
                const u64 inflow = u64(n) * (same ? 2 : 1); const u64 end = std::max(start + inflow + p.O_tgt, in_all);
                b.apply_inflow += n; if (same) b.same_group_extra += n; b.o_op += p.O_tgt; if (end > start + inflow + p.O_tgt) b.hbm_stall += end - (start + inflow + p.O_tgt);
                pl_done = pld; end2 = end1; end1 = end; cur = end; prev_same = same; have_prev = true; last_upd[o] = std::max(last_upd[o], end);
                rec_start.push_back(start); return true;
            };
            for (size_t t = 0; t < F; ++t) {
                for (u64 q = dptr[t]; q < dptr[t + 1]; ++q) { const DefArm& A = darms[dlist[q]]; if (pend.on && pend.f == A.sf) flush(true, 0); bool any = false; for (int ai = 0; ai < 2; ++ai) any |= arm(A, ai, true, t);
                    const u64 dc = cdiv(A.words, p.base_dec_wpc), busy = u64(A.nv) + A.nh; if (dc > busy && any) { b.decode_stall += dc - busy; cur += dc - busy; } }
                flush(true, 0);
                const u64 ld = ensure_loaded(t); if (ld > cur) { b.mem_wait += ld - cur; cur = ld; }
                const uint32_t w_eff = V.pack_bd ? dfac[t].dw : dfac[t].w; const u64 td = tdiag(w_eff);
                const u64 len = u64(dfac[t].R) + dfac[t].C, post = V.drain == 0 ? p.drain : ((len || early_tgt[t]) ? p.L_rmw : 0);
                if (!V.diag_indep) {
                    const u64 pre = V.drain == 0 ? p.drain : (last_upd[t] && last_upd[t] + p.L_rmw > cur ? last_upd[t] + p.L_rmw - cur : 0);
                    b.drains += pre + post; b.factor_diag += td; b.factor_panel += len; cur += pre + td + len + post; cp[t] = cur; if (!early_tgt[t]) store(t);
                } else {
                    const u64 gate = std::max(last_upd[t] ? last_upd[t] + (V.drain == 0 ? p.drain : p.L_rmw) : 0, ld);
                    const u64 ds = std::max(diag_free, gate), de = ds + td;
                    diag_free = (V.diag_pipe && (!V.pipe_max_w || w_eff <= V.pipe_max_w)) ? ds + std::max<u64>(1, w_eff) : de;
                    pend.on = true; pend.f = t; pend.de = de; pend.td = td; pend.len = len; pend.post = post;
                }
                if (eptr[t + 1] > eptr[t]) {
                    flush(true, 0);                                     // the group needs t complete
                    for (u64 q = eptr[t]; q < eptr[t + 1]; ++q) { const DefArm& A = darms[elist[q]]; bool any = false; for (int ai = 0; ai < 2; ++ai) any |= arm(A, ai, false, A.o);
                        const u64 dc = cdiv(A.words, p.base_dec_wpc), busy = u64(A.nv) + A.nh; if (dc > busy && any) { b.decode_stall += dc - busy; cur += dc - busy; } }
                    cur += p.L_rmw; b.drains += p.L_rmw; store(t);
                }
            }
            flush(true, 0);
            const u64 endt = std::max({cur, mem_w + p.hbm_lat}); b.tail = endt - cur; b.total = b.sum(); r.comp_end = cur; r.mem_end = mem_w;
            if (b.total != endt) ok_sum = false;
            return r;
        };
        for (const Variant& V : p.hybrid_variants) {
            Result::Hybrid hy; hy.var = V; hy.N = N; hy.M = M; hy.owners = F; hy.deferred_owners = K; hy.peak_all_early = peak0; hy.peak = peakK; hy.max_shape = max_shape; hy.fits = peakK <= p.pool_addrs;
            hy.run = simulate(V, def); hy.run0 = K ? simulate(V, none) : hy.run;
            if (!ok_sum) { res.error = "hybrid breakdown does not add up"; res.ok = false; return res; }
            res.hybrid.push_back(hy);
        }
    }
    return res;
}
}  // namespace cyc
