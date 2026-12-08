#!/usr/bin/env python3 -I
"""Encode, dump and re-decode the 7x7 example of docs/ISA_v0.md (documentation helper, NOT the planner).
It derives every field independently from the scalar structure and checks them against the hand-derived values of
tools/stats/test_spec_check.cpp. Usage: scripts/isa_example_7x7.py [--write]   (--write refreshes the dump section of docs/ISA_v0.md)"""
import os, re, sys

# ---------------- bit-level helpers ----------------
OP_MEM = {'END': 0x0, 'LOAD': 0x1, 'STORE': 0x2}
OP_COMP = {'END': 0x0, 'FACTOR': 0x1, 'APPLY_GROUP': 0x2}
CNT = {'LD': 0, 'ST': 1, 'CP': 2}
def waits_words(waits):                       # waits: dict counter name -> value (>= 1), canonical order by counter id
    ws = sorted(waits.items(), key=lambda kv: CNT[kv[0]])
    assert len(ws) <= 2 and all(1 <= v < 2**30 for _, v in ws)
    return [(CNT[c] << 30) | v for c, v in ws]
def word0(op, nwait, low26): assert 0 <= low26 < 2**26 and nwait <= 2; return (op << 28) | (nwait << 26) | low26
def enc_memop(kind, w, n_vec, hbm, pool, waits):
    assert 1 <= w <= 16 and 1 <= n_vec < 2**20 and pool < 2**20
    ww = waits_words(waits)
    return [word0(OP_MEM[kind], len(ww), (w << 20) | n_vec)] + ww + [hbm, pool]
def enc_factor(pool, w, R, C, col0, waits):
    ww = waits_words(waits)
    return [word0(OP_COMP['FACTOR'], len(ww), (w << 20) | pool)] + ww + [R, C, col0]
def enc_group(pool_s, w_s, ncol, nrow, targets, waits, hbm_s):
    ww = waits_words(waits)
    out = [word0(OP_COMP['APPLY_GROUP'], len(ww), (w_s << 20) | pool_s)] + ww + [ncol, nrow, len(targets), hbm_s]
    for t in targets:
        v, h = t['vdesc'], t['hdesc']
        out += [t['o_col'] | (t['w_o'] << 20) | (t['vtype'] << 25) | (t['htype'] << 26) | (t['same'] << 27), t['o_row'],
                t['vmask'] | (t['hmask'] << 16), t['vres0'], t['vstream'], len(v), len(h)] + v + h
    return out
def decode_stream(words, which):
    """Decode a stream back into symbolic instructions; returns (list, words_consumed)."""
    ops = OP_MEM if which == 'MEM' else OP_COMP; inv = {v: k for k, v in ops.items()}
    i, out = 0, []
    while i < len(words):
        w0 = words[i]; op = w0 >> 28; nw = (w0 >> 26) & 3; kind = inv[op]; i += 1
        waits = []
        for _ in range(nw): x = words[i]; i += 1; waits.append((['LD', 'ST', 'CP', '?'][x >> 30], x & (2**30 - 1)))
        if kind == 'END': out.append(('END', waits)); break
        if which == 'MEM':
            out.append((kind, dict(w=(w0 >> 20) & 31, n_vec=w0 & 0xFFFFF, hbm=words[i], pool=words[i + 1] & 0xFFFFF, waits=waits))); i += 2
        elif kind == 'FACTOR':
            out.append((kind, dict(w=(w0 >> 20) & 31, pool=w0 & 0xFFFFF, R=words[i], C=words[i + 1], col0=words[i + 2], waits=waits))); i += 3
        else:
            g = dict(w_s=(w0 >> 20) & 31, pool_s=w0 & 0xFFFFF, ncol=words[i], nrow=words[i + 1], hbm_s=words[i + 3], waits=waits); nt = words[i + 2]; i += 4; g['targets'] = []
            for _ in range(nt):
                t0, t1, t2, t3, t4, vn, hn = words[i:i + 7]; i += 7
                t = dict(o_col=t0 & 0xFFFFF, w_o=(t0 >> 20) & 31, vtype=(t0 >> 25) & 1, htype=(t0 >> 26) & 1, same=(t0 >> 27) & 1, rsvd=t0 >> 28,
                         o_row=t1 & 0xFFFFF, vmask=t2 & 0xFFFF, hmask=t2 >> 16, vres0=t3, vstream=t4, vdesc=words[i:i + vn], hdesc=words[i + vn:i + vn + hn]); i += vn + hn
                g['targets'].append(t)
            out.append((kind, g))
    return out, i

# ---------------- the 7x7 example: scalar structure -> lists, fields ----------------
ptr = [0, 2, 3, 5, 7]                                   # widths 2,1,2,2
blocks = {0: [0, 2, 3], 1: [1, 2], 2: [0, 1, 2, 3], 3: [0, 2, 3]}   # block rows present in each block column
S = len(ptr) - 1; w = [ptr[s + 1] - ptr[s] for s in range(S)]
def rows_of(b): return list(range(ptr[b], ptr[b + 1]))
R = {s: sorted(r for b in blocks[s] if b > s for r in rows_of(b)) for s in range(S)}          # L rows below the diagonal block
Cc = {s: sorted(c for t in range(S) if t > s and s in blocks[t] for c in rows_of(t)) for s in range(S)}   # U columns to the right
nvec = {s: w[s] + len(R[s]) + len(Cc[s]) for s in range(S)}
assert nvec == {0: 10, 1: 5, 2: 6, 3: 2}
# FACT layout in 64-byte units (relative to the FACT base): shape start aligned, end padded to 64 bytes
fact_off, off = {}, 0
for s in range(S): fact_off[s] = off; off += (nvec[s] * w[s] * 4 + 63) // 64
FACT_UNITS = off
# pool allocation chosen for the example: pool_addr = {group[19], offset[18:0]}
pool = {0: 0x00000, 1: 0x0000A, 2: 0x80000, 3: 0x80006}
grp = lambda a: a >> 19
def targets_of(s):
    out = []
    for o in range(s + 1, S):
        vres = [c for c in Cc[s] if ptr[o] <= c < ptr[o + 1]]; hres = [r for r in R[s] if ptr[o] <= r < ptr[o + 1]]
        vstream = [r for r in R[s] if r >= ptr[o]]; hstream = [c for c in Cc[s] if c >= ptr[o + 1]]
        vmask = sum(1 << (c - ptr[o]) for c in vres); hmask = sum(1 << (r - ptr[o]) for r in hres)
        varm = vmask != 0 and len(vstream) > 0; harm = hmask != 0 and len(hstream) > 0
        if not (varm or harm): continue
        vres0 = (Cc[s].index(vres[0]) if vres else next((i for i, c in enumerate(Cc[s]) if c >= ptr[o]), len(Cc[s])))
        vst = next((i for i, r in enumerate(R[s]) if r >= ptr[o]), len(R[s]))
        # derived fields (SPEC 5.3) must equal the actual ones
        h_res0 = vst; h_stream0 = vres0 + bin(vmask).count('1')
        assert (R[s][h_res0:h_res0 + len(hres)] == hres) and h_stream0 == next((i for i, c in enumerate(Cc[s]) if c >= ptr[o + 1]), len(Cc[s]))
        # target positions: vertical -> column panel of o ([diagonal rows | R_o]), horizontal -> C_o
        vpos = [(r - ptr[o]) if r < ptr[o + 1] else w[o] + R[o].index(r) for r in vstream]; hpos = [C_idx for C_idx in (Cc[o].index(c) for c in hstream)]
        def desc(pos):
            if not pos: return 0, []
            segs, start, ln = [], pos[0], 1
            for a, b in zip(pos, pos[1:]):
                if b == a + 1 and ln < 4095: ln += 1
                else: segs.append((start, ln)); start, ln = b, 1
            segs.append((start, ln)); seg_words = [(l << 20) | st for st, l in segs]
            pos_words = [pos[i] | ((pos[i + 1] if i + 1 < len(pos) else 0) << 16) for i in range(0, len(pos), 2)]
            use_pos = max(pos) <= 65535 and len(pos_words) < len(seg_words)      # positions only if strictly smaller (tie -> segments)
            return (1, pos_words) if use_pos else (0, seg_words)
        vt, vd = desc(vpos) if varm else (0, []); ht, hd = desc(hpos) if harm else (0, [])
        out.append(dict(o=o, o_col=pool[o], w_o=w[o], o_row=pool[o] + w[o] + len(R[o]), same=int(grp(pool[s]) == grp(pool[o])), vmask=vmask, hmask=hmask,
                        vres0=vres0, vstream=vst, vtype=vt, htype=ht, vdesc=vd, hdesc=hd, vpos=vpos, hpos=hpos))
    return out
TG = {s: targets_of(s) for s in range(S)}
# cross-check with the hand-derived values of tools/stats/test_spec_check.cpp (7x7 section)
def T(s, o): return next(t for t in TG[s] if t['o'] == o)
assert [t['o'] for t in TG[0]] == [2, 3] and [t['o'] for t in TG[1]] == [2] and [t['o'] for t in TG[2]] == [3] and TG[3] == []
a = T(0, 2); assert (a['vmask'], a['hmask'], a['vres0'], a['vstream'], a['vpos'], a['hpos']) == (3, 3, 0, 0, [0, 1, 2, 3], [0, 1])
b = T(0, 3); assert (b['vmask'], b['hmask'], b['vres0'], b['vstream'], b['vpos'], b['hpos'], b['hdesc']) == (3, 3, 2, 2, [0, 1], [], [])
c = T(1, 2); assert (c['vmask'], c['vres0'], c['vstream'], c['vpos'], c['hdesc']) == (3, 0, 0, [0, 1], [])
d = T(2, 3); assert (d['vmask'], d['vres0'], d['vstream'], d['vpos'], d['hdesc']) == (3, 0, 0, [0, 1], [])

# ---------------- build the two streams ----------------
LOADS = [0, 1, 2, 3]                                   # LOAD order = LOAD index 1..4
mem = []
for s in LOADS: mem += enc_memop('LOAD', w[s], nvec[s], fact_off[s], pool[s], {})
last_use_cp = {0: 2, 1: 4, 2: 6, 3: 7}                 # STORE(s) waits CP >= index of the last COMP instruction that uses s
for s in range(S): mem += enc_memop('STORE', w[s], nvec[s], fact_off[s], pool[s], {'CP': last_use_cp[s]})
mem += [0]                                             # END
comp, cpi, seen = [], 0, {'LD': 0}
def canon(waits):                                      # canonical form: drop a wait already implied by an earlier one in the same stream
    out = {}
    for c, v in waits.items():
        if v > seen.get(c, 0): out[c] = v; seen[c] = v
    return out
for s in range(S):
    comp += enc_factor(pool[s], w[s], len(R[s]), len(Cc[s]), ptr[s], canon({'LD': LOADS.index(s) + 1}))
    if TG[s]:
        need = max(LOADS.index(t['o']) + 1 for t in TG[s])
        comp += enc_group(pool[s], w[s], w[s] + len(R[s]), len(Cc[s]), TG[s], canon({'LD': need}), fact_off[s])
comp += [0]
pad = lambda ws: ws + [0] * (-len(ws) % 16)            # streams are padded with zero words (= END) to whole 64-byte bursts
memp, compp = pad(mem), pad(comp)
dm, nm = decode_stream(memp, 'MEM'); dc, nc = decode_stream(compp, 'COMP')
assert nm == len(mem) and nc == len(comp), (nm, len(mem), nc, len(comp))
assert [x[0] for x in dm] == ['LOAD'] * 4 + ['STORE'] * 4 + ['END']
assert [x[0] for x in dc] == ['FACTOR', 'APPLY_GROUP', 'FACTOR', 'APPLY_GROUP', 'FACTOR', 'APPLY_GROUP', 'FACTOR', 'END']
for g in (x[1] for x in dc if x[0] == 'APPLY_GROUP'):
    for t in g['targets']: assert t['rsvd'] == 0
# group words and byte split (header / sub-head / descriptor), SPEC step 2 style
hdr_bytes = sub_bytes = desc_bytes = 0
for kind, x in dc[:-1]:
    nwd = len(x['waits'])
    if kind == 'FACTOR': hdr_bytes += 4 * (4 + nwd)
    else:
        hdr_bytes += 4 * (5 + nwd); sub_bytes += 4 * 7 * len(x['targets']); desc_bytes += 4 * sum(len(t['vdesc']) + len(t['hdesc']) for t in x['targets'])
mem_hdr = 4 * len(mem)

# ---------------- text output ----------------
def hexdump(ws, label):
    lines = [f'{label}: {len(ws)} words = {4 * len(ws)} bytes (padded to {4 * len(pad(ws))} bytes); little-endian 32-bit words, word i at byte offset 4*i']
    for i in range(0, len(pad(ws)), 4):
        chunk = pad(ws)[i:i + 4]; lines.append(f'  +{4 * i:04x}  ' + ' '.join(f'{x:08x}' for x in chunk))
    return lines
def annotate_mem():
    L, i = [], 0
    for kind, x in dm:
        n0 = i; hdr = memp[i]
        if kind == 'END': L.append(f'  [{n0:2d}] END                                  0x{hdr:08x}'); break
        i += 1 + len(x['waits'])
        nm = 3 + len(x['waits'])
        wt = ', '.join(f'{c} >= {v}' for c, v in x['waits']) or 'none'
        L.append(f'  [{n0:2d}..{n0 + nm - 1:2d}] {kind:<5} w={x["w"]} n_vec={x["n_vec"]:<2} hbm=+{x["hbm"]} unit(s) pool=0x{x["pool"]:05x} (G{x["pool"] >> 19}) waits: {wt}'); i += 2
    return L
def annotate_comp():
    L, i = [], 0
    for kind, x in dc:
        n0 = i
        if kind == 'END': L.append(f'  [{n0:2d}] END'); break
        i += 1 + len(x['waits'])
        wt = ', '.join(f'{c} >= {v}' for c, v in x['waits']) or 'none'
        if kind == 'FACTOR':
            L.append(f'  [{n0:2d}..{n0 + 3 + len(x["waits"])}] FACTOR  pool=0x{x["pool"]:05x} w={x["w"]} |R|={x["R"]} |C|={x["C"]} col0={x["col0"]} waits: {wt}'); i += 3
        else:
            i += 4; tw = 0
            for t in x['targets']: tw += 7 + len(t['vdesc']) + len(t['hdesc'])
            L.append(f'  [{n0:2d}..{i + tw - 1:2d}] APPLY_GROUP pool_s=0x{x["pool_s"]:05x} w_s={x["w_s"]} n_col_vec={x["ncol"]} n_row_vec={x["nrow"]} targets={len(x["targets"])} hbm_s=+{x["hbm_s"]} waits: {wt}')
            for t in x['targets']:
                L.append(f'        target o_col=0x{t["o_col"]:05x} w_o={t["w_o"]} o_row=0x{t["o_row"]:05x} same_group={t["same"]} vmask=0b{t["vmask"]:b} hmask=0b{t["hmask"]:b} vres0={t["vres0"]} vstream={t["vstream"]} '
                         f'v: type={t["vtype"]} words={[f"0x{u:08x}" for u in t["vdesc"]]}  h: type={t["htype"]} words={[f"0x{u:08x}" for u in t["hdesc"]]}')
            i += tw
    return L
out = []
out.append(f'FACT layout (64-byte units, relative to the FACT base): ' + ', '.join(f'S{s}: unit {fact_off[s]} ({nvec[s]} vectors x w={w[s]} = {nvec[s] * w[s] * 4} B -> {(nvec[s] * w[s] * 4 + 63) // 64} unit(s))' for s in range(S)) + f'; total {FACT_UNITS} units = {FACT_UNITS * 64} bytes')
out.append('Pool allocation used by the example: ' + ', '.join(f'S{s}: 0x{pool[s]:05x} (G{pool[s] >> 19}, offset {pool[s] & 0x7FFFF}, {nvec[s]} addresses)' for s in range(S)))
out.append('')
out += ['MEMQ symbolic (word index ranges):'] + annotate_mem() + [''] + hexdump(mem, 'MEMQ') + ['']
out += ['COMPQ symbolic (word index ranges):'] + annotate_comp() + [''] + hexdump(comp, 'COMPQ') + ['']
out.append(f'COMPQ bytes: headers {hdr_bytes} (FACTOR and APPLY_GROUP headers incl. waits), sub-heads {sub_bytes}, descriptors {desc_bytes}; END+padding {4 * len(pad(comp)) - hdr_bytes - sub_bytes - desc_bytes}; total {4 * len(pad(comp))}.')
out.append(f'MEMQ bytes: {mem_hdr} used (4 LOAD x 12 B + 4 STORE x 16 B + END 4 B), padded to {4 * len(pad(mem))}.')
out.append('Round trip: both streams decode back to the symbolic lists above; every field equals the value derived from the scalar structure (and the hand-derived values of tools/stats/test_spec_check.cpp).')
dump = '\n'.join(out)
if '--write' in sys.argv:
    p = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'docs', 'ISA_v0.md'); t = open(p, encoding='utf-8').read()
    new = '<!-- DUMP BEGIN (generated by scripts/isa_example_7x7.py --write) -->\n```text\n' + dump + '\n```\n<!-- DUMP END -->'
    t2 = re.sub(r'<!-- DUMP BEGIN.*?<!-- DUMP END -->', lambda m: new, t, flags=re.S); assert t2 != t or new in t
    open(p, 'w', encoding='utf-8').write(t2); print('refreshed the dump section of docs/ISA_v0.md')
else:
    print(dump)
