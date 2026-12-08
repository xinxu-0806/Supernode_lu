// cyclemodel — cycle model of the M0 hardware (SPEC_v0 v0.3 section 8: decode charging, MEMQ head-of-line blocking, DIAGQ on its own unit, "all-deferred" estimate).
// It reads the same binary MEMQ / COMPQ / DIAGQ streams (ISA_v0.1) as the golden. All parameters are in one config file (cyclemodel.cfg); every (O_op, DEC_WPC) pair of the sweep
// and every experiment variant is simulated in one pass over the stream. The definitions are in docs/CYCLE_MODEL.md.
#pragma once
#include "isa.h"
#include <cstdint>
#include <string>
#include <vector>

namespace cyc {
struct Variant {                     // experiment switches (docs/CYCLE_MODEL.md section 6). With ISA_v0.1 streams the early model always has an independent diagonal unit
                                     // fed by DIAGQ and drains only between TRSM(s) and APPLY_GROUP(s) (SPEC 5.4); drain / diag_indep / load_waits_sr only matter to the deferred estimates
    uint32_t tdiag = 0;              // 0: 40 + 30 w, 1: 20 + 10 w, 2: 15 for w = 1 and 20 + 10 w otherwise
    uint32_t drain = 0;              // 0: two drains of `drain` cycles per FACTOR, 1: only what the data dependences need (pre: until the last update to o has landed; post: L_rmw if panels follow)
    bool diag_indep = false;         // the diagonal stage of FACTOR(o) runs on its own unit as soon as o's last update has landed, overlapping independent APPLY work
    uint32_t src_buffer = 0;         // > 0: a source whose L-shape has at most this many vectors is read from a dedicated buffer: no same-group halving for its arms
    bool pack_bd = false;            // G3 (1): a packed BTF supernode is block diagonal: T_diag by the width of its largest block (needs diag_w)
    bool diag_pipe = false;          // G3 (2): pipelined diagonal unit (with diag_indep): independent FACTORs enter every max(1, w) cycles, latency T_diag
    uint32_t pipe_max_w = 0;
    bool load_waits_sr = false;      // J: a LOAD that waits on ST (pool reuse) may start once the earlier STOREs have been read out of the pool (SR), not when their write responses arrived         // with diag_pipe: only FACTORs whose diagonal width is <= this are pipelined (0 = all); wider ones occupy the unit for T_diag
    bool operator==(const Variant& v) const { return tdiag == v.tdiag && drain == v.drain && diag_indep == v.diag_indep && src_buffer == v.src_buffer && pack_bd == v.pack_bd && diag_pipe == v.diag_pipe && pipe_max_w == v.pipe_max_w && load_waits_sr == v.load_waits_sr; }
    std::string label() const { return "t" + std::to_string(tdiag) + "r" + std::to_string(drain) + (diag_indep ? "i" : "s") + "b" + std::to_string(src_buffer) + (pack_bd ? "P" : "") + (diag_pipe ? "Q" : "") + (diag_pipe && pipe_max_w ? std::to_string(pipe_max_w) : "") + (load_waits_sr ? "W" : ""); }
};
struct Params {
    // SPEC 8 initial values
    uint32_t L_rmw = 12, drain = 16, T_diag_base = 40, T_diag_per_w = 30, T_diag_sq = 0, hbm_lat = 150;   // T_diag(w) = (base + per_w * w + sq * w^2 + cu * w^3) / den
    uint32_t T_diag_cu = 0, T_diag_den = 1;   // M0 RTL Diag (serial w x w loops, cosim exw1..16): (192 + 47 w + 81 w^2 + 40 w^3) / 6, exact for w = 1..16
    uint32_t T_diag_w1 = 0;   // > 0: T_diag(1) (the M0 Diag has a w = 1 fast path)
    uint64_t t_diag(uint32_t w) const { const uint64_t x = w; if (w == 1 && T_diag_w1) return T_diag_w1; return (T_diag_base + T_diag_per_w * x + T_diag_sq * x * x + T_diag_cu * x * x * x) / (T_diag_den ? T_diag_den : 1); }
    uint32_t L_pool = 0, L_exec = 0;  // > 0: L_rmw = L_exec + L_pool (array pipeline from the inflow vector to the written result, then the pool write path to its acknowledgement); set by load()
    uint32_t hbm_lat_write = 0;      // write-response latency (0 = hbm_lat)
    // HBM bandwidth per transfer size (bytes of one LOAD / STORE or one 4 KB request): {size threshold, GB/s}; empty = 64 B per cycle
    std::vector<std::pair<uint32_t, double>> rd_bw, wr_bw;
    double freq_mhz = 250.0;
    // model choices that SPEC 8 does not fix (see docs/CYCLE_MODEL.md section 2)
    uint32_t fetch_lat = 150;        // first-burst latency of the instruction fetch (HBM read), then one 64-byte burst per cycle per queue
    uint32_t dec_ahead = 2;          // header items the decoder may run ahead of the executor of its queue
    double preload_rate = 1.0;       // resident vectors per cycle into the double-buffered M (halved while a same-group arm streams)
    bool preload_serial = false;     // M0 kernel (2026-12-02): M is single-buffered; the resident rows of an arm (and the 2 w rows of a TRSM) are loaded one per cycle after the previous arm's last beat, not overlapped
    double stream_cost_w = 0;        // + this x the source width w_s (board: wider sources cost more per beat)
    double stream_cost = 1.0;        // board calibration (2026-12-06): array cycles per streamed beat (APPLY inflow, TRSM panel) when the source is in the other group / the buffer
    double pivchk_beat = 0;          // > 0: a PIVCHK occupies MEM o_op + this many cycles per 16-value beat (board: serial read, check, write per beat)
    double same_group_cost = 2.0;    // cycles per beat of an arm whose source and target are in the same pool group (the pool group has two ports: 3 accesses per beat)
    uint32_t T_diag_overlap = 0;     // > 0: a DIAG may start this many cycles before the previous DIAG ends (opt1: DiagFront reads the next block while DiagBack factors)
    uint32_t mem_serial = 0, L_ld_fixed = 0, L_st_fixed = 0; double ld_per_vec = 1, st_per_vec = 1;
    int32_t ld_occ_fixed = -1, st_occ_fixed = -1; double occ_per_vec = 1, st_occ_per_vec = -1;   // st_occ_per_vec < 0: occ_per_vec   // >= 0 (what-if: consecutive LOADs / STOREs overlapped): the unit is busy *_occ_fixed + occ_per_vec x n_vec, done still after L_*_fixed + *_per_vec x n_vec   // > 0 (M0 RTL, cosim 2026-12-06): MemLoad / MemStore are two units fed in order by MemDecode; each LOAD / STORE occupies its unit
                                                               // L_*_fixed + *_per_vec x n_vec cycles (it waits for all its pool acks / HBM write responses before the next one); done at the end of that
        uint32_t O_diag = 0;             // fixed cycles per DIAG on the diagonal unit besides T_diag (DIAGQ decode, end-of-instruction handshakes; M0 RTL calibration)
    uint32_t O_tgt = 0;              // fixed overhead per target record (not part of the O_op sweep)
    uint32_t defer_window = 3;       // all-deferred mode: shapes that may be resident at the same time (the SPEC text says 1: only the owner being processed; both are reported)
    std::vector<uint32_t> O_op_sweep = {0, 8, 32}, dec_wpc_sweep = {2, 4, 8};
    uint32_t base_O_op = 0, base_dec_wpc = 4;
    std::vector<uint32_t> prefetch_depths, inflight_limits;   // H2: deferred mode with a request-level read channel, for every (N, M); empty = not run
    std::vector<Variant> hybrid_variants;     // hybrid early / deferred estimate (M2, 2026-11-30) with these switches; needs the deferred data (want_deferred)
    uint32_t pool_addrs = 327680;             // POOL_ADDR for the hybrid owner selection
    std::vector<Variant> deferred_variants;   // H3: deferred runs (request-level channel, every (W, N, M)) with these switches and the source-availability rule
    std::vector<Variant> variants;   // extra timelines at (base_O_op, base_dec_wpc) besides the sweep
    bool load(const std::string& path, std::string& err);
    std::string dump() const;
};
struct Breakdown {   // cycles on the COMP engine's critical timeline; the entries add up to `total`
    uint64_t apply_inflow = 0, same_group_extra = 0, preload_stall = 0, factor_diag = 0, factor_panel = 0, drains = 0, o_op = 0, mem_wait = 0, fetch_stall = 0, decode_stall = 0, hbm_stall = 0, tail = 0;
    uint64_t o_op_trsm = 0, o_op_group = 0, o_tgt = 0, preload_trsm = 0;   // parts (not added to sum): o_op of TRSM / APPLY_GROUP instructions, per-arm O_tgt; preload_stall of TRSM arms
    uint64_t diag_port = 0;          // array cycles lost to DIAG pool accesses on the group the array writes (port arbitration, SPEC 5.4 / ISA_v0.1 D10)
    uint64_t total = 0;
    uint64_t sum() const { return apply_inflow + same_group_extra + preload_stall + factor_diag + factor_panel + drains + o_op + mem_wait + fetch_stall + decode_stall + hbm_stall + tail + diag_port; }
};
struct Run {
    uint32_t o_op = 0, dec_wpc = 0, window = 0, prefetch = 0, inflight = 0; Variant var; Breakdown b; uint64_t mem_busy = 0, comp_end = 0, mem_end = 0;   // prefetch / inflight > 0: H2 deferred run
    uint64_t hbm_read_bytes = 0, onchip_peak_addrs = 0, max_shape_addrs = 0;   // max_shape_addrs: largest single L-shape (deferred runs)
    uint64_t diag_busy = 0, diag_wait_ld = 0, diag_wait_cp = 0, diag_wait_other = 0, diag_end = 0;   // early runs: diagonal unit compute, waits by binding counter (as the RTL's performance block)
    bool h3 = false;                 // deferred run of the H3 model (variant + source availability)      // data read from HBM (LOADs, plus source reads in the deferred mode); largest sum of resident shapes
};
struct Result {
    bool ok = false; std::string error;
    uint64_t loads = 0, stores = 0, factors = 0, groups = 0, targets = 0, arms = 0, diags = 0, pivchks = 0;   // factors = TRSMs
    uint64_t inflow_beats = 0, same_group_beats = 0, preload_vectors = 0;
    uint64_t inflow_by_src[3] = {0, 0, 0}, same_by_src[3] = {0, 0, 0};   // inflow beats whose source L-shape has <= 4096 / 16384 / 65536 vectors, and the same-group part of them
    double update_macs = 0, panel_macs = 0;       // useful multiply-adds (arms: stream x resident rows x w_s; TRSM panels: (R + C) x w^2)
    uint64_t mem_bytes = 0, comp_bytes = 0, diag_bytes = 0;
    std::vector<Run> early;                       // early update, as in the stream: the O_op x DEC_WPC sweep first, then the variants
    struct Hybrid { Variant var; uint32_t N = 0, M = 0; uint64_t owners = 0, deferred_owners = 0, peak_all_early = 0, peak = 0, max_shape = 0; bool fits = false; Run run, run0; };   // run0: the same timeline with no owner deferred (consistency reference)
    std::vector<Hybrid> hybrid;                   // hybrid estimate per hybrid variant (N = largest prefetch depth, M = largest in-flight limit)
    // lower bounds at (base_O_op), calibrated step latencies: critical path = longest path over the true data dependences (LOAD -> updates landed -> DIAG -> TRSM landed
    // -> APPLY arms of its group -> the targets' DIAGs ..., STOREs last), no queue order, no unit or array sharing; resources = busy cycles of the diagonal unit
    // (T_diag + O_diag - T_diag_overlap per DIAG), of the array (every COMPQ instruction: O_op, resident rows, beats, O_tgt) and of the MEM engine
    uint64_t lb_cpath = 0, lb_diag = 0, lb_array = 0, lb_mem = 0, lb_unmatched = 0;   // unmatched: shapes not found by pool address (bound then not valid)
    std::vector<Run> deferred;                    // all-deferred estimate (empty when not requested): window = defer_window, then window 1
    double array_util(const Run& r) const { return r.b.total ? (update_macs + panel_macs) / (256.0 * double(r.b.total)) : 0.0; }
};
// tids: shape index of each target record's target (planner's target_ids.bin): needed by the deferred estimates
Result run(const uint32_t* mem, size_t mem_words, const uint32_t* comp, size_t comp_words, const uint32_t* diag, size_t diag_words, const Params& p, bool want_deferred, const uint32_t* tids = nullptr, size_t n_tids = 0);
}  // namespace cyc
