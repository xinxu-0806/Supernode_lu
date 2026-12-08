#!/usr/bin/env python3 -I
"""7x7 example of docs/ISA_v0.2_DELTA.md (documentation helper, NOT the planner): ISA_v0.1 plus (1) no implicit drain: a COMPQ read of something an earlier
COMPQ instruction wrote must be covered by a CP wait, directly or through other waits; (2) a source-buffer word [11:0] sb_off, [12] sb_en in TRSM and
APPLY_GROUP, allocated by the planner as a ring of 4096 vectors.
Builds the three streams for the 7x7 of ISA_v0 section 10 (hand-chosen pool allocation, INV_RING_DEPTH = 1), derives the waits by its own last-writer /
coverage rule, decodes the words back, runs the three-queue abstract execution with the ring check and an independent coverage check, and runs three
negative examples (an uncovered read, a three-queue deadlock, a ring overwrite).
Usage: scripts/isa_v02_example_7x7.py [--write]   (--write refreshes the dump section of docs/ISA_v0.2_DELTA.md)"""
import os, re, sys
HERE = os.path.dirname(os.path.abspath(__file__)); src = open(os.path.join(HERE, 'isa_example_7x7.py'), encoding='utf-8').read()
exec(src[:src.index('# ---------------- build the two streams')])          # structure, lists, fields, target records of the v0 example

CNT = {'LD': 0, 'ST': 1, 'CP': 2, 'DG': 3, 'SR': 4}
OP_COMP = {'END': 0x0, 'APPLY_GROUP': 0x2, 'TRSM': 0x3}
OP_DIAG = {'END': 0x0, 'DIAG': 0x1}
OP_MEM = {'END': 0x0, 'LOAD': 0x1, 'STORE': 0x2, 'PIVCHK': 0x3}
RING, SB = 1, 4096
def waits_words(waits):
    ws = sorted(waits.items(), key=lambda kv: CNT[kv[0]]); assert len(ws) <= 2 and all(1 <= v < 2**29 for _, v in ws)
    return [(CNT[c] << 29) | v for c, v in ws]
def sbw(off, en): return (off & 0xFFF) | (en << 12)
def enc_mem(kind, w_, n_vec, hbm, pool_, waits): ww = waits_words(waits); return [word0(OP_MEM[kind], len(ww), (w_ << 20) | n_vec)] + ww + [hbm, pool_]
def enc_trsm(pool_, w_, R_, C_, sb, waits): ww = waits_words(waits); return [word0(OP_COMP['TRSM'], len(ww), (w_ << 20) | pool_)] + ww + [R_, C_, sb]
def enc_diag(pool_, w_, col0, dw, packed, waits): ww = waits_words(waits); return [word0(OP_DIAG['DIAG'], len(ww), (w_ << 20) | pool_)] + ww + [col0, dw | (packed << 5)]
def enc_group(pool_s, w_s, ncol, nrow, targets, sb, waits, hbm_s):
    ww = waits_words(waits); out = [word0(OP_COMP['APPLY_GROUP'], len(ww), (w_s << 20) | pool_s)] + ww + [ncol, nrow, len(targets), hbm_s, sb]
    for t in targets:
        v, h = t['vdesc'], t['hdesc']
        out += [t['o_col'] | (t['w_o'] << 20) | (t['vtype'] << 25) | (t['htype'] << 26) | (t['same'] << 27), t['o_row'], t['vmask'] | (t['hmask'] << 16), t['vres0'], t['vstream'], len(v), len(h)] + v + h
    return out
def expand(desc, typ, n):
    if typ == 0: return [ (d & 0xFFFFF) + q for d in desc for q in range(d >> 20) ]
    return [ (desc[k // 2] >> (16 * (k % 2))) & 0xFFFF for k in range(n) ]
def target_writes(t):        # vectors of o written by a target record: vertical arm -> column panel position p, horizontal -> row panel w_o + |R_o| + p
    o = t['o']; assert t['vtype'] == 0 and t['htype'] == 0   # the 7x7 uses segment descriptors only
    vp = expand(t['vdesc'], t['vtype'], 2 * len(t['vdesc'])) if t['vdesc'] else []
    hp = expand(t['hdesc'], t['htype'], 2 * len(t['hdesc'])) if t['hdesc'] else []
    return [(o, p) for p in vp] + [(o, w[o] + len(R[o]) + p) for p in hp]

# ---------------- COMPQ order and ordinals (naive M0 order) ----------------
LOADS = [0, 1, 2, 3]
order = []
for s in range(S): order.append(('T', s)); order += [('G', s)] if TG[s] else []
cp_ord = {it: k + 1 for k, it in enumerate(order)}
last_use = {s: cp_ord[('G', s)] if TG[s] else cp_ord[('T', s)] for s in range(S)}
def canon_factory():
    seen = {}
    def canon(waits):
        out = {}
        for c, v in waits.items():
            if v > seen.get(c, 0): out[c] = v; seen[c] = v
        return out
    return canon
mem = []
for s in LOADS: mem += enc_mem('LOAD', w[s], nvec[s], fact_off[s], pool[s], {})
for s in range(S): mem += enc_mem('STORE', w[s], nvec[s], fact_off[s], pool[s], {'CP': last_use[s]})
mem += [0]
cov_load = {k + 1: 0 for k in range(S)}                 # no STORE precedes a LOAD here
# DIAGQ in TRSM order (= s order here); DIAG k waits LD and CP >= max(last update of s, TRSM k - R)
cd, diag, diag_waits, cov_diag = canon_factory(), [], {}, {0: 0}
for k, s in enumerate(range(S), start=1):
    last_upd = max([cp_ord[('G', t)] for t in range(S) if any(x['o'] == s for x in TG[t])], default=0)
    ring = cp_ord[('T', s - RING)] if s - RING >= 0 else 0
    need = {'LD': LOADS.index(s) + 1}
    if max(last_upd, ring): need['CP'] = max(last_upd, ring)
    diag_waits[s] = dict(need); diag += enc_diag(pool[s], w[s], ptr[s], w[s], 0, cd(need))
    cov_diag[k] = max(cov_diag[k - 1], need.get('CP', 0), cov_load[need['LD']])
diag += [0]
# COMPQ: source buffer as a ring from slot 0 (only TRSMs with a group); CP waits from the last writer of every vector read, written only if not covered
cc, comp, lastw, cov, sb_ptr, sb = canon_factory(), [], {}, 0, 0, {}
for it in order:
    kind, s = it; ordv = cp_ord[it]
    if kind == 'T':
        reads = [(s, i) for i in range(w[s], nvec[s])]
        need_cp = max([lastw.get(x, 0) for x in reads], default=0); c0 = max(cov, cov_diag[s + 1])
        waits = {'DG': s + 1}
        if need_cp > c0: waits['CP'] = need_cp
        np_ = nvec[s] - w[s]
        sb[s] = (sb_ptr, 1) if TG[s] and 1 <= np_ <= SB else (0, 0)
        if sb[s][1]: sb_ptr = (sb_ptr + np_) % SB
        comp += enc_trsm(pool[s], w[s], len(R[s]), len(Cc[s]), sbw(*sb[s]), cc(waits)); cov = max(c0, need_cp)
        for x in reads: lastw[x] = ordv
    else:
        writes = [x for t in TG[s] for x in target_writes(t)]
        reads = [(s, i) for i in range(w[s], nvec[s])] + writes
        need_cp = max(lastw.get(x, 0) for x in reads); need_ld = max(LOADS.index(t['o']) + 1 for t in TG[s] + [{'o': s}])
        c0 = max(cov, cov_load[need_ld]); waits = {'LD': need_ld}
        if need_cp > c0: waits['CP'] = need_cp
        comp += enc_group(pool[s], w[s], w[s] + len(R[s]), len(Cc[s]), TG[s], sbw(*sb[s]), cc(waits), fact_off[s]); cov = max(c0, need_cp)
        for x in writes: lastw[x] = ordv
comp += [0]
pad = lambda ws: ws + [0] * (-len(ws) % 16)

# ---------------- decoder (three queues) ----------------
NAMES = {0: 'LD', 1: 'ST', 2: 'CP', 3: 'DG', 4: 'SR'}
def decode(words, which):
    i, out = 0, []
    while True:
        w0 = words[i]; op = w0 >> 28; nw = (w0 >> 26) & 3; assert nw <= 2 and (w0 >> 25) & 1 == 0; i0 = i; i += 1
        waits = []
        for _ in range(nw): x = words[i]; i += 1; assert (x >> 29) in NAMES, 'reserved counter id'; waits.append((NAMES[x >> 29], x & (2**29 - 1)))
        if op == 0: assert w0 & 0x3FFFFFF == 0; out.append(dict(kind='END', waits=waits, pos=i0)); return out, i
        if which == 'MEM':
            assert op in (1, 2, 3)
            if op == 3: out.append(dict(kind='PIVCHK', n=w0 & 0xFFFFF, hbm=words[i], col0=words[i + 1], waits=waits, pos=i0)); i += 2
            else: out.append(dict(kind='LOAD' if op == 1 else 'STORE', w=(w0 >> 20) & 31, n_vec=w0 & 0xFFFFF, hbm=words[i], pool=words[i + 1], waits=waits, pos=i0)); i += 2
        elif which == 'DIAG':
            assert op == 1 and words[i + 1] >> 6 == 0
            out.append(dict(kind='DIAG', w=(w0 >> 20) & 31, pool=w0 & 0xFFFFF, col0=words[i], dw=words[i + 1] & 31, packed=(words[i + 1] >> 5) & 1, waits=waits, pos=i0)); i += 2
        elif op == 3:
            assert words[i + 2] >> 13 == 0
            out.append(dict(kind='TRSM', w=(w0 >> 20) & 31, pool=w0 & 0xFFFFF, R=words[i], C=words[i + 1], sb_off=words[i + 2] & 0xFFF, sb_en=(words[i + 2] >> 12) & 1, waits=waits, pos=i0)); i += 3
        else:
            assert op == 2, f'illegal COMPQ opcode {op}'
            assert words[i + 4] >> 13 == 0
            nt = words[i + 2]; g = dict(kind='APPLY_GROUP', w_s=(w0 >> 20) & 31, pool_s=w0 & 0xFFFFF, ncol=words[i], nrow=words[i + 1], hbm_s=words[i + 3], sb_off=words[i + 4] & 0xFFF, sb_en=(words[i + 4] >> 12) & 1, waits=waits, pos=i0, targets=[]); i += 5
            for _ in range(nt):
                t = words[i:i + 7]; vn, hn = t[5], t[6]
                g['targets'].append(dict(o_col=t[0] & 0xFFFFF, w_o=(t[0] >> 20) & 31, vtype=(t[0] >> 25) & 1, htype=(t[0] >> 26) & 1, o_row=t[1], vmask=t[2] & 0xFFFF, hmask=t[2] >> 16,
                                         vres0=t[3], vstream=t[4], vdesc=words[i + 7:i + 7 + vn], hdesc=words[i + 7 + vn:i + 7 + vn + hn])); i += 7 + vn + hn
            out.append(g)

# ---------------- abstract execution with the ring and an independent coverage check (on the decoded words, by pool address) ----------------
def abstract(qs, ring_depth):
    cnt = {c: 0 for c in CNT}; pc = {q: 0 for q in qs}; trsm_done = diag_done = 0; diags = []; errors = []
    covq = {'MEMQ': {}, 'DIAGQ': {}, 'COMPQ': {}}; cur = {'MEMQ': {}, 'DIAGQ': {}, 'COMPQ': {}}
    loads = []; stores = []; comps = []; dlist = []
    lw = {}; sbuf = {}                                   # last writer per pool address ('L'|'D'|'C', ordinal); source-buffer slot -> (writer, pool_s, vector)
    def mx(a, b): return {k: max(a.get(k, 0), b.get(k, 0)) for k in set(a) | set(b)}
    def coverage(q, ins):
        c = dict(cur[q])
        for cn, v in ins['waits']:
            base = {'LD': {'L': v}, 'CP': {'C': v}, 'DG': {'D': v}}.get(cn, {})
            ref = {'LD': loads, 'CP': comps, 'DG': dlist, 'ST': stores, 'SR': stores}[cn]
            c = mx(c, base); c = mx(c, ref[v - 1]) if v - 1 < len(ref) else c
        return c
    def check(addr, c, where):
        if addr in lw and c.get(lw[addr][0], 0) < lw[addr][1]: errors.append(f"{where}: reads pool address 0x{addr:05x} written by {lw[addr][0]}{lw[addr][1]} without a covering wait")
    def ready(ins): return all(cnt[c] >= v for c, v in ins['waits'])
    while True:
        moved = False
        for q, L in qs.items():
            while True:
                ins = L[pc[q]]
                if ins['kind'] == 'END' or not ready(ins): break
                c = coverage(q, ins); cur[q] = c
                if ins['kind'] == 'LOAD':
                    loads.append(c); cnt['LD'] += 1
                    for i in range(ins['n_vec']): lw[ins['pool'] + i] = ('L', cnt['LD'])
                elif ins['kind'] == 'STORE':
                    stores.append(c); cnt['SR'] += 1; cnt['ST'] += 1
                    for i in range(ins['n_vec']): check(ins['pool'] + i, c, f"MEMQ word {ins['pos']}")
                elif ins['kind'] == 'DIAG':
                    if diag_done - trsm_done >= ring_depth: errors.append(f"DIAG {diag_done + 1} (DIAGQ word {ins['pos']}) would overwrite ring slot {diag_done % ring_depth} before TRSM {diag_done + 1 - ring_depth} consumed it")
                    for i in range(ins['w']): check(ins['pool'] + i, c, f"DIAGQ word {ins['pos']}")
                    diag_done += 1; cnt['DG'] += 1; dlist.append(c); diags.append((ins['pool'], ins['w']))
                    for i in range(ins['w']): lw[ins['pool'] + i] = ('D', diag_done)
                elif ins['kind'] == 'TRSM':
                    if trsm_done >= len(diags) or diags[trsm_done] != (ins['pool'], ins['w']): errors.append(f"TRSM {trsm_done + 1} does not match DIAG {trsm_done + 1}")
                    trsm_done += 1; cnt['CP'] += 1; comps.append(c); n = ins['R'] + ins['C']
                    for i in range(n): check(ins['pool'] + ins['w'] + i, c, f"COMPQ word {ins['pos']}"); lw[ins['pool'] + ins['w'] + i] = ('C', cnt['CP'])
                    if ins['sb_en']:
                        for i in range(n): sbuf[(ins['sb_off'] + i) % SB] = (cnt['CP'], ins['pool'], ins['w'] + i)
                else:
                    n = ins['ncol'] - ins['w_s'] + ins['nrow']
                    for i in range(n):
                        if ins['sb_en']:
                            wr, ps, vi = sbuf.get((ins['sb_off'] + i) % SB, (0, -1, -1))
                            if (ps, vi) != (ins['pool_s'], ins['w_s'] + i): errors.append(f"COMPQ word {ins['pos']}: source-buffer slot does not hold vector {ins['w_s'] + i}")
                            elif c.get('C', 0) < wr: errors.append(f"COMPQ word {ins['pos']}: reads source-buffer slot written by C{wr} without a covering wait")
                        else: check(ins['pool_s'] + ins['w_s'] + i, c, f"COMPQ word {ins['pos']}")
                    wr_addr = []
                    for t in ins['targets']:
                        R_s = ins['ncol'] - ins['w_s']; vlen = R_s - t['vstream']; hlen = ins['nrow'] - t['vres0'] - bin(t['vmask']).count('1')
                        if t['vdesc']: wr_addr += [t['o_col'] + p for p in expand(t['vdesc'], t['vtype'], vlen)]
                        if t['hdesc']: wr_addr += [t['o_row'] + p for p in expand(t['hdesc'], t['htype'], hlen)]
                    for a in wr_addr: check(a, c, f"COMPQ word {ins['pos']}")
                    cnt['CP'] += 1; comps.append(c)
                    for a in wr_addr: lw[a] = ('C', cnt['CP'])
                pc[q] += 1; moved = True
        if all(qs[q][pc[q]]['kind'] == 'END' for q in qs): return (not errors, '; '.join(errors) or 'all three queues reached END, every read covered', cnt)
        if not moved:
            stuck = '; '.join(f"{q} stuck at {qs[q][pc[q]]['kind']} (word {qs[q][pc[q]]['pos']}) waiting " + ', '.join(f'{c} >= {v}' for c, v in qs[q][pc[q]]['waits']) for q in qs if qs[q][pc[q]]['kind'] != 'END')
            return (False, 'deadlock: ' + stuck, cnt)
dm, nm = decode(pad(mem), 'MEM'); dc, nc = decode(pad(comp), 'COMP'); dd, nd = decode(pad(diag), 'DIAG')
assert (nm, nc, nd) == (len(mem), len(comp), len(diag))
ok, msg, cnt = abstract({'MEMQ': dm, 'DIAGQ': dd, 'COMPQ': dc}, RING); assert ok, msg
assert cnt == {'LD': 4, 'ST': 4, 'CP': 7, 'DG': 4, 'SR': 4}, cnt
# hand-derived expectation of the derived waits and source-buffer words (independent of the derivation above)
exp = {('T', 0): ({'DG': 1}, (0, 1)), ('G', 0): ({'LD': 4, 'CP': 1}, (0, 1)), ('T', 1): ({'DG': 2}, (8, 1)), ('G', 1): ({'CP': 3}, (8, 1)),
       ('T', 2): ({'DG': 3}, (12, 1)), ('G', 2): ({'CP': 5}, (12, 1)), ('T', 3): ({'DG': 4}, (0, 0))}
got = {}
for x, it in zip([y for y in dc if y['kind'] != 'END'], order): got[it] = (dict(x['waits']), (x['sb_off'], x['sb_en']))
assert got == exp, got
# negative 1: GROUP S1 with CP >= 2 instead of 3 (its source's TRSM is instruction 3): the coverage check must report the read of S1's panels
neg = list(comp); p1 = dc[[i for i, y in enumerate(dc) if y['kind'] == 'APPLY_GROUP'][1]]['pos']; assert neg[p1 + 1] == (2 << 29) | 3; neg[p1 + 1] = (2 << 29) | 2
okn, msgn, _ = abstract({'MEMQ': dm, 'DIAGQ': dd, 'COMPQ': decode(pad(neg), 'COMP')[0]}, RING); assert not okn and 'without a covering wait' in msgn, msgn
# negative 2 (three-queue deadlock): DIAG S0 waits CP >= 1 (= TRSM S0), TRSM S0 waits DG >= 1
n_mem = enc_mem('LOAD', 1, 1, 0, 0, {}) + enc_mem('STORE', 1, 1, 0, 0, {'CP': 1}) + [0]
n_comp = enc_trsm(0, 1, 0, 0, 0, {'DG': 1}) + [0]; n_diag = enc_diag(0, 1, 0, 1, 0, {'LD': 1, 'CP': 1}) + [0]
ok1, msg1, _ = abstract({'MEMQ': decode(pad(n_mem), 'MEM')[0], 'DIAGQ': decode(pad(n_diag), 'DIAG')[0], 'COMPQ': decode(pad(n_comp), 'COMP')[0]}, 1)
assert not ok1 and msg1.startswith('deadlock'), msg1
# negative 3 (ring overwrite): RING = 1 but without the ring wait on DIAG S1 (CP >= 1)
cd2 = canon_factory(); diag2 = []
for s in range(S):
    need = dict(diag_waits[s]); need.pop('CP', None) if s == 1 else None; diag2 += enc_diag(pool[s], w[s], ptr[s], w[s], 0, cd2(need))
diag2 += [0]
ok2, msg2, _ = abstract({'MEMQ': dm, 'DIAGQ': decode(pad(diag2), 'DIAG')[0], 'COMPQ': dc}, RING)
assert not ok2 and 'overwrite ring slot' in msg2, msg2

# ---------------- text ----------------
def hexdump(ws, label):
    L = [f'{label}: {len(ws)} words = {4 * len(ws)} bytes (padded to {4 * len(pad(ws))} bytes)']
    for i in range(0, len(pad(ws)), 4): L.append(f'  +{4 * i:04x}  ' + ' '.join(f'{x:08x}' for x in pad(ws)[i:i + 4]))
    return L
def sym(dec, which):
    L = []
    for x in dec:
        wt = ', '.join(f'{c} >= {v}' for c, v in x['waits']) or 'none'
        if x['kind'] == 'END': L.append(f"  [{x['pos']:2d}] END"); continue
        if which == 'MEM': L.append(f"  [{x['pos']:2d}] {x['kind']:<5} w={x['w']} n_vec={x['n_vec']:<2} hbm=+{x['hbm']} pool=0x{x['pool']:05x} waits: {wt}")
        elif x['kind'] == 'DIAG': L.append(f"  [{x['pos']:2d}] DIAG  pool=0x{x['pool']:05x} w={x['w']} col0={x['col0']} dw={x['dw']} packed={x['packed']} waits: {wt}")
        elif x['kind'] == 'TRSM': L.append(f"  [{x['pos']:2d}] TRSM  pool=0x{x['pool']:05x} w={x['w']} |R|={x['R']} |C|={x['C']} sb_off={x['sb_off']} sb_en={x['sb_en']} waits: {wt}")
        else: L.append(f"  [{x['pos']:2d}] APPLY_GROUP pool_s=0x{x['pool_s']:05x} w_s={x['w_s']} n_col_vec={x['ncol']} n_row_vec={x['nrow']} targets={len(x['targets'])} hbm_s=+{x['hbm_s']} sb_off={x['sb_off']} sb_en={x['sb_en']} waits: {wt} (target records as in ISA_v0 section 10)")
    return L
out = [f'Same structure, FACT layout and pool allocation as ISA_v0 section 10; INV_RING_DEPTH = {RING}; naive COMPQ order (M0).',
       'COMP ordinals (CP): ' + ', '.join(f"{'TRSM' if k[0] == 'T' else 'APPLY_GROUP'} S{k[1]} = {v}" for k, v in sorted(cp_ord.items(), key=lambda kv: kv[1])), '',
       'Source buffer (ring of 4096 vectors from slot 0, only TRSMs whose shape has a group): S0 panels 8 -> sb_off 0; S1 4 -> 8; S2 4 -> 12; S3 (no group) sb_en 0.', '']
out += ['MEMQ (unchanged from v0.1):'] + sym(dm, 'MEM') + [''] + hexdump(mem, 'MEMQ') + ['']
out += ['DIAGQ (unchanged from v0.1):'] + sym(dd, 'DIAG') + [''] + hexdump(diag, 'DIAGQ') + ['']
out += ['COMPQ:'] + sym(dc, 'COMP') + [''] + hexdump(comp, 'COMPQ') + ['']
out += [f'Abstract execution (three queues, zero latency, ring and coverage checks): {msg}; final counters LD {cnt["LD"]}, ST {cnt["ST"]}, CP {cnt["CP"]}, DG {cnt["DG"]}, SR {cnt["SR"]}.',
        'Waits written by the coverage rule: GROUP S0 CP >= 1 (TRSM S0), GROUP S1 CP >= 3 (TRSM S1; also covers GROUP S0\'s writes to S2), GROUP S2 CP >= 5 (TRSM S2);',
        '  TRSM S2 reads S2\'s panels last written by GROUP S1 (4): covered through DG >= 3 -> DIAG S2 (CP >= 4), so no CP wait on the TRSM.',
        f'Negative 1 (GROUP S1 waits CP >= 2 instead of 3): {msgn.split(";")[0]}.', f'Negative 2 (DIAG S0 waits CP >= 1, TRSM S0 waits DG >= 1): {msg1}.', f'Negative 3 (INV_RING_DEPTH = 1, ring wait of DIAG S1 removed): {msg2}.']
dump = '\n'.join(out)
if '--write' in sys.argv:
    p = os.path.join(os.path.dirname(HERE), 'docs', 'ISA_v0.2_DELTA.md'); t = open(p, encoding='utf-8').read()
    new = '<!-- DUMP BEGIN (generated by scripts/isa_v02_example_7x7.py --write) -->\n```text\n' + dump + '\n```\n<!-- DUMP END -->'
    t2 = re.sub(r'<!-- DUMP BEGIN.*?<!-- DUMP END -->', lambda m: new, t, flags=re.S); open(p, 'w', encoding='utf-8').write(t2); print('refreshed docs/ISA_v0.2_DELTA.md')
else: print(dump)
