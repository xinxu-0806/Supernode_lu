#!/usr/bin/env python3 -I
"""7x7 example of docs/ISA_v0.1_DELTA.md (documentation helper, NOT the planner): FACTOR split into DIAG (third stream DIAGQ, counter DG) and TRSM.
Reuses the scalar structure, lists, fields and encoders of scripts/isa_example_7x7.py; builds MEMQ / COMPQ / DIAGQ, decodes them back, runs the
three-queue abstract execution (zero latency) and the ring-slot check, and runs the two negative examples.
Usage: scripts/isa_v01_example_7x7.py [--write]   (--write refreshes the dump section of docs/ISA_v0.1.md)"""
import os, re, sys
HERE = os.path.dirname(os.path.abspath(__file__)); src = open(os.path.join(HERE, 'isa_example_7x7.py'), encoding='utf-8').read()
exec(src[:src.index('# ---------------- build the two streams')])          # structure, lists, fields, encoders of v0

CNT = {'LD': 0, 'ST': 1, 'CP': 2, 'DG': 3, 'SR': 4}             # v0.1: counter id 3 bits [31:29], value 29 bits [28:0]
OP_COMP = {'END': 0x0, 'APPLY_GROUP': 0x2, 'TRSM': 0x3}                 # 0x1 (FACTOR of v0) is reserved in v0.1
OP_DIAG = {'END': 0x0, 'DIAG': 0x1}
OP_MEM1 = {'END': 0x0, 'LOAD': 0x1, 'STORE': 0x2, 'PIVCHK': 0x3}       # PIVCHK: batch pivot check of runs of 1x1 BTF blocks (I1)
RING = 1                                                                # INV_RING_DEPTH used by the example (shows the ring wait)
def waits_words(waits):
    ws = sorted(waits.items(), key=lambda kv: CNT[kv[0]]); assert len(ws) <= 2 and all(1 <= v < 2**29 for _, v in ws)
    return [(CNT[c] << 29) | v for c, v in ws]
def enc_mem1(kind, w_, n_vec, hbm, pool_, waits):
    ww = waits_words(waits); return [word0(OP_MEM1[kind], len(ww), (w_ << 20) | n_vec)] + ww + [hbm, pool_]
def enc_pivchk(hbm, n, col0, waits):
    ww = waits_words(waits); assert 1 <= n < 2**20; return [word0(OP_MEM1['PIVCHK'], len(ww), n)] + ww + [hbm, col0]
def enc_trsm(pool_, w_, R_, C_, waits):
    ww = waits_words(waits); return [word0(OP_COMP['TRSM'], len(ww), (w_ << 20) | pool_)] + ww + [R_, C_]
def enc_diag(pool_, w_, col0, dw, packed, waits):
    ww = waits_words(waits); return [word0(OP_DIAG['DIAG'], len(ww), (w_ << 20) | pool_)] + ww + [col0, dw | (packed << 5)]
def enc_group1(pool_s, w_s, ncol, nrow, targets, waits, hbm_s):          # APPLY_GROUP is unchanged; re-encode with the v0.1 counter table
    ww = waits_words(waits); out = [word0(OP_COMP['APPLY_GROUP'], len(ww), (w_s << 20) | pool_s)] + ww + [ncol, nrow, len(targets), hbm_s]
    for t in targets:
        v, h = t['vdesc'], t['hdesc']
        out += [t['o_col'] | (t['w_o'] << 20) | (t['vtype'] << 25) | (t['htype'] << 26) | (t['same'] << 27), t['o_row'], t['vmask'] | (t['hmask'] << 16), t['vres0'], t['vstream'], len(v), len(h)] + v + h
    return out

# ---------------- streams ----------------
LOADS = [0, 1, 2, 3]
# COMPQ order: TRSM(s), APPLY_GROUP(s) for s = 0..3 -> CP ordinals
cp_ord, k = {}, 0
for s in range(S):
    k += 1; cp_ord[('T', s)] = k
    if TG[s]: k += 1; cp_ord[('G', s)] = k
last_use = {s: cp_ord[('G', s)] if TG[s] else cp_ord[('T', s)] for s in range(S)}
mem = []
for s in LOADS: mem += enc_mem1('LOAD', w[s], nvec[s], fact_off[s], pool[s], {})
for s in range(S): mem += enc_mem1('STORE', w[s], nvec[s], fact_off[s], pool[s], {'CP': last_use[s]})
mem += [0]
def canon_factory():
    seen = {}
    def canon(waits):
        out = {}
        for c, v in waits.items():
            if v > seen.get(c, 0): out[c] = v; seen[c] = v
        return out
    return canon
cc, cd = canon_factory(), canon_factory()
comp, diag, diag_waits = [], [], {}
for s in range(S):                                                       # DIAGQ: DIAG(s), k = s + 1
    last_upd = max([cp_ord[('G', t)] for t in range(S) if any(x['o'] == s for x in TG[t])], default=0)
    ring = cp_ord[('T', s - RING)] if s - RING >= 0 else 0                 # slot (k-1) mod R is free once TRSM k-R has consumed it
    need = {'LD': LOADS.index(s) + 1}
    if max(last_upd, ring): need['CP'] = max(last_upd, ring)
    diag_waits[s] = dict(need); diag += enc_diag(pool[s], w[s], ptr[s], w[s], 0, cd(need))
diag += [0]
for s in range(S):
    comp += enc_trsm(pool[s], w[s], len(R[s]), len(Cc[s]), cc({'DG': s + 1}))
    if TG[s]:
        need = max(LOADS.index(t['o']) + 1 for t in TG[s])
        comp += enc_group1(pool[s], w[s], w[s] + len(R[s]), len(Cc[s]), TG[s], cc({'LD': need}), fact_off[s])
comp += [0]
pad = lambda ws: ws + [0] * (-len(ws) % 16)

# ---------------- decoder (three queues) and abstract execution ----------------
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
            assert op == 1; assert words[i + 1] >> 6 == 0
            out.append(dict(kind='DIAG', w=(w0 >> 20) & 31, pool=w0 & 0xFFFFF, col0=words[i], dw=words[i + 1] & 31, packed=(words[i + 1] >> 5) & 1, waits=waits, pos=i0)); i += 2
        elif op == 3:
            out.append(dict(kind='TRSM', w=(w0 >> 20) & 31, pool=w0 & 0xFFFFF, R=words[i], C=words[i + 1], waits=waits, pos=i0)); i += 2
        else:
            assert op == 2, f'illegal COMPQ opcode {op} (0x1 = FACTOR is reserved in v0.1)'
            nt = words[i + 2]; g = dict(kind='APPLY_GROUP', w_s=(w0 >> 20) & 31, pool_s=w0 & 0xFFFFF, ncol=words[i], nrow=words[i + 1], hbm_s=words[i + 3], waits=waits, pos=i0, targets=[]); i += 4
            for _ in range(nt):
                t = words[i:i + 7]; vn, hn = t[5], t[6]; g['targets'].append(dict(o_col=t[0] & 0xFFFFF, w_o=(t[0] >> 20) & 31, same=(t[0] >> 27) & 1, o_row=t[1], vmask=t[2] & 0xFFFF, hmask=t[2] >> 16,
                                                                                vres0=t[3], vstream=t[4], vdesc=words[i + 7:i + 7 + vn], hdesc=words[i + 7 + vn:i + 7 + vn + hn])); i += 7 + vn + hn
            out.append(g)
def abstract(qs, ring_depth):
    """Three in-order queues, zero latency: an instruction completes as soon as all its waits hold. Returns (ok, message, counters).
    Also checks the inverse ring: TRSM k uses the slot written by DIAG k (same pool address and width), and DIAG k may only start when TRSM k-R has completed."""
    cnt = {'LD': 0, 'ST': 0, 'CP': 0, 'DG': 0, 'SR': 0}; pc = {q: 0 for q in qs}; trsm_done = 0; diag_done = 0; diags = []; errors = []
    def ready(ins): return all(cnt[c] >= v for c, v in ins['waits'])
    while True:
        moved = False
        for q, ins_list in qs.items():
            while True:
                ins = ins_list[pc[q]]
                if ins['kind'] == 'END' or not ready(ins): break
                if ins['kind'] == 'LOAD': cnt['LD'] += 1
                elif ins['kind'] == 'STORE': cnt['SR'] += 1; cnt['ST'] += 1      # zero latency: read-out and write response complete together
                elif ins['kind'] == 'PIVCHK': pass
                elif ins['kind'] == 'DIAG':
                    if diag_done - trsm_done >= ring_depth: errors.append(f"DIAG {diag_done + 1} (DIAGQ word {ins['pos']}) would overwrite ring slot {diag_done % ring_depth} before TRSM {diag_done + 1 - ring_depth} consumed it")
                    diags.append((ins['pool'], ins['w'])); diag_done += 1; cnt['DG'] += 1
                elif ins['kind'] == 'TRSM':
                    if trsm_done >= len(diags) or diags[trsm_done] != (ins['pool'], ins['w']): errors.append(f"TRSM {trsm_done + 1} (COMPQ word {ins['pos']}) does not match DIAG {trsm_done + 1}")
                    trsm_done += 1; cnt['CP'] += 1
                else: cnt['CP'] += 1
                pc[q] += 1; moved = True
        if all(qs[q][pc[q]]['kind'] == 'END' for q in qs): return (not errors, '; '.join(errors) or 'all three queues reached END', cnt)
        if not moved:
            stuck = '; '.join(f"{q} stuck at {qs[q][pc[q]]['kind']} (word {qs[q][pc[q]]['pos']}) waiting " + ', '.join(f'{c} >= {v}' for c, v in qs[q][pc[q]]['waits']) for q in qs if qs[q][pc[q]]['kind'] != 'END')
            return (False, 'deadlock: ' + stuck + f"; counters {cnt}", cnt)
dm, nm = decode(pad(mem), 'MEM'); dc, nc = decode(pad(comp), 'COMP'); dd, nd = decode(pad(diag), 'DIAG')
assert (nm, nc, nd) == (len(mem), len(comp), len(diag))
ok, msg, cnt = abstract({'MEMQ': dm, 'COMPQ': dc, 'DIAGQ': dd}, RING); assert ok, msg
assert cnt == {'LD': 4, 'ST': 4, 'CP': 7, 'DG': 4, 'SR': 4}, cnt
# negative 1 (deadlock across three queues): DIAG S0 waits CP >= 1 (= TRSM S0), TRSM S0 waits DG >= 1
n_mem = enc_mem1('LOAD', 1, 1, 0, 0, {}) + enc_mem1('STORE', 1, 1, 0, 0, {'CP': 1}) + [0]
n_comp = enc_trsm(0, 1, 0, 0, {'DG': 1}) + [0]; n_diag = enc_diag(0, 1, 0, 1, 0, {'LD': 1, 'CP': 1}) + [0]
ok1, msg1, _ = abstract({'MEMQ': decode(pad(n_mem), 'MEM')[0], 'COMPQ': decode(pad(n_comp), 'COMP')[0], 'DIAGQ': decode(pad(n_diag), 'DIAG')[0]}, 1)
assert not ok1 and msg1.startswith('deadlock'), msg1
# negative 2 (ring overwrite): the 7x7 streams with RING = 1 but without the ring wait on DIAG S1 (CP >= 1)
cd2 = canon_factory(); diag2 = []
for s in range(S):
    need = dict(diag_waits[s]); need.pop('CP', None) if s == 1 else None; diag2 += enc_diag(pool[s], w[s], ptr[s], w[s], 0, cd2(need))
diag2 += [0]
ok2, msg2, _ = abstract({'MEMQ': dm, 'COMPQ': dc, 'DIAGQ': decode(pad(diag2), 'DIAG')[0]}, RING)
assert not ok2 and 'overwrite ring slot' in msg2, msg2


# ---------------- example 2: pool reuse waits on SR, and a PIVCHK ----------------
# The 7x7 shapes with S1 placed on S0's addresses (G0+0, reused after S0's last use, CP 2): LOAD S1 waits SR >= 1 (S0's read-out), not ST.
# A run of 20 1x1 BTF blocks (columns 7..26 of a larger matrix, FP32 values at FACT unit 5..6) is checked by one PIVCHK.
pool2 = dict(pool); pool2[1] = 0x00000
mem2 = enc_mem1('LOAD', w[0], nvec[0], fact_off[0], pool2[0], {}) + enc_mem1('LOAD', w[2], nvec[2], fact_off[2], pool2[2], {}) + enc_mem1('LOAD', w[3], nvec[3], fact_off[3], pool2[3], {})
mem2 += enc_mem1('STORE', w[0], nvec[0], fact_off[0], pool2[0], {'CP': last_use[0]}) + enc_mem1('LOAD', w[1], nvec[1], fact_off[1], pool2[1], {'SR': 1})
mem2 += enc_pivchk(5, 20, 7, {})   # the planner puts PIVCHK right after the last LOAD (it never delays a LOAD)
mem2 += enc_mem1('STORE', w[1], nvec[1], fact_off[1], pool2[1], {'CP': last_use[1]}) + enc_mem1('STORE', w[2], nvec[2], fact_off[2], pool2[2], {'CP': last_use[2]}) + enc_mem1('STORE', w[3], nvec[3], fact_off[3], pool2[3], {'CP': last_use[3]}) + [0]
dm2, nm2 = decode(pad(mem2), 'MEM'); assert nm2 == len(mem2) and [x['kind'] for x in dm2] == ['LOAD'] * 3 + ['STORE', 'LOAD', 'PIVCHK', 'STORE', 'STORE', 'STORE', 'END']
# COMPQ / DIAGQ of example 2: the LOAD order is S0, S2, S3, S1, so the LD values change (S1 is load 4)
LOADS2 = [0, 2, 3, 1]; cc2, cd2b = canon_factory(), canon_factory(); comp2, diag2b = [], []
for s in range(S):
    last_upd = max([cp_ord[('G', t)] for t in range(S) if any(x['o'] == s for x in TG[t])], default=0); ring = cp_ord[('T', s - RING)] if s - RING >= 0 else 0
    need = {'LD': LOADS2.index(s) + 1}
    if max(last_upd, ring): need['CP'] = max(last_upd, ring)
    diag2b += enc_diag(pool2[s], w[s], ptr[s], w[s], 0, cd2b(need))
diag2b += [0]
for s in range(S):
    comp2 += enc_trsm(pool2[s], w[s], len(R[s]), len(Cc[s]), cc2({'DG': s + 1}))
    if TG[s]:
        tg = [dict(t, o_col=pool2[t['o']], o_row=pool2[t['o']] + w[t['o']] + len(R[t['o']]), same=int((pool2[s] >> 19) == (pool2[t['o']] >> 19))) for t in TG[s]]
        comp2 += enc_group1(pool2[s], w[s], w[s] + len(R[s]), len(Cc[s]), tg, cc2({'LD': max(LOADS2.index(t['o']) + 1 for t in TG[s])}), fact_off[s])
comp2 += [0]
ok3, msg3, cnt3 = abstract({'MEMQ': dm2, 'COMPQ': decode(pad(comp2), 'COMP')[0], 'DIAGQ': decode(pad(diag2b), 'DIAG')[0]}, RING); assert ok3, msg3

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
        if which == 'MEM' and x['kind'] == 'PIVCHK': L.append(f"  [{x['pos']:2d}] PIVCHK n={x['n']} hbm=+{x['hbm']} col0={x['col0']} waits: {wt}")
        elif which == 'MEM': L.append(f"  [{x['pos']:2d}] {x['kind']:<5} w={x['w']} n_vec={x['n_vec']:<2} hbm=+{x['hbm']} pool=0x{x['pool']:05x} waits: {wt}")
        elif x['kind'] == 'DIAG': L.append(f"  [{x['pos']:2d}] DIAG  pool=0x{x['pool']:05x} w={x['w']} col0={x['col0']} dw={x['dw']} packed={x['packed']} waits: {wt}")
        elif x['kind'] == 'TRSM': L.append(f"  [{x['pos']:2d}] TRSM  pool=0x{x['pool']:05x} w={x['w']} |R|={x['R']} |C|={x['C']} waits: {wt}")
        else: L.append(f"  [{x['pos']:2d}] APPLY_GROUP pool_s=0x{x['pool_s']:05x} w_s={x['w_s']} n_col_vec={x['ncol']} n_row_vec={x['nrow']} targets={len(x['targets'])} hbm_s=+{x['hbm_s']} waits: {wt} (target records as in ISA_v0 section 10)")
    return L
out = [f'Same structure, FACT layout and pool allocation as ISA_v0 section 10; INV_RING_DEPTH = {RING}.',
       'COMP ordinals (CP): ' + ', '.join(f"{'TRSM' if k[0] == 'T' else 'APPLY_GROUP'} S{k[1]} = {v}" for k, v in sorted(cp_ord.items(), key=lambda kv: kv[1])), '']
out += ['MEMQ (unchanged from v0):'] + sym(dm, 'MEM') + [''] + hexdump(mem, 'MEMQ') + ['']
out += ['DIAGQ:'] + sym(dd, 'DIAG') + [''] + hexdump(diag, 'DIAGQ') + ['']
out += ['COMPQ:'] + sym(dc, 'COMP') + [''] + hexdump(comp, 'COMPQ') + ['']
out += [f'Abstract execution (three queues, zero latency): {msg}; final counters LD {cnt["LD"]}, ST {cnt["ST"]}, CP {cnt["CP"]}, DG {cnt["DG"]}.',
        f'Negative 1 (DIAG S0 waits CP >= 1, TRSM S0 waits DG >= 1): {msg1}.', f'Negative 2 (INV_RING_DEPTH = 1, ring wait of DIAG S1 removed): {msg2}.', '',
        'Example 2 (S1 reuses S0\'s pool addresses; one PIVCHK for a run of 20 1x1 BTF blocks): MEMQ'] + sym(dm2, 'MEM') + [''] + hexdump(mem2, 'MEMQ (example 2)') + ['', f'Abstract execution of example 2: {msg3}; final counters {cnt3}.']
dump = '\n'.join(out)
if '--write' in sys.argv:
    p = os.path.join(os.path.dirname(HERE), 'docs', 'ISA_v0.1.md'); t = open(p, encoding='utf-8').read()
    new = '<!-- DUMP BEGIN (generated by scripts/isa_v01_example_7x7.py --write) -->\n```text\n' + dump + '\n```\n<!-- DUMP END -->'
    t2 = re.sub(r'<!-- DUMP BEGIN.*?<!-- DUMP END -->', lambda m: new, t, flags=re.S); open(p, 'w', encoding='utf-8').write(t2); print('refreshed docs/ISA_v0.1.md')
else: print(dump)
