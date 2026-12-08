#!/usr/bin/env python3
"""calib_compare.py COSIM_LOG CYCLE_REPORT [PREFIX] : RTL performance block (tb_m0 --perf, from the LOG) against the cycle model's prediction for the same streams.
Environment CALIB_CFG = the model configuration (for O_diag). PREFIX is the model run to compare with (default: the first run in the report, e.g. early.o42.d1 = base_O_op / base_dec_wpc of the configuration). Prints a table: item, RTL, model, error (RTL - model) / model.
Items that are definitions (beat counts) must agree exactly; times are cycle counts of the RTL simulation (250 MHz clock of the testbench)."""
import os, re, sys
log, rep = sys.argv[1], sys.argv[2]; pre = sys.argv[3] if len(sys.argv) > 3 else None
perf = {}
for l in open(log, errors='replace'):
    m = re.match(r'PERF (\w+)(.*)', l)
    if not m: continue
    unit = m.group(1); kv = dict(re.findall(r'(\w+)=([0-9a-fx]+)', m.group(2)))
    perf[unit if unit != 'magic' else 'top'] = {k: int(v, 16) if k == 'magic' else int(v) for k, v in kv.items()}
mod = {}
for l in open(rep):
    if '=' in l:
        k, v = l.strip().split('=', 1); mod.setdefault(k, v)
        if pre is None and k.endswith('.total'): pre = k[:-len('.total')]
def M(k):
    v = mod.get(pre + '.' + k, mod.get(k)); return float(v) if v is not None else None
rows = []
def add(name, rtl, model, note=''): rows.append((name, rtl, model, note))
top, ce, md, dg, ld, st, ex, cp = (perf.get(k, {}) for k in ('top', 'compengine', 'memdecode', 'diag', 'memload', 'memstore', 'arrayexec', 'cp'))
add('total cycles', top.get('total_cycles'), M('total'), 'model: max(COMP end, MEM end, last CP, last DG)')
add('COMPQ done (ArrayExec END)', ex.get('t_end'), M('comp_end'), 'model: last array beat issued')
add('MEMQ done (MemStore END)', st.get('t_end'), M('mem_end'), 'model: last STORE response')
add('array beats: APPLY inflow', ex.get('apply_beats'), M('apply_inflow'), 'must agree exactly')
add('array beats: TRSM panels', ex.get('trsm_beats'), M('factor_panel'), 'must agree exactly')
add('resident rows (APPLY + TRSM)', ex.get('resident_rows'), (M('preload_vectors') or 0) + 2 * (float(mod.get('factors', 0)) and 0) if False else M('preload_vectors'), 'RTL also loads 2 w rows per TRSM; compare APPLY part below')
add('COMP waits on CP (drains)', ce.get('wait_cp'), M('drains'), 'model: drains')
add('COMP waits on DG (diagonal unit)', ce.get('wait_dg'), M('factor_diag'), 'model: factor_diag')
add('COMP waits on LD / ST / SR', (ce.get('wait_ld', 0) + ce.get('wait_st', 0) + ce.get('wait_sr', 0)) if ce else None, M('mem_wait'), 'model: mem_wait')
add('MemLoad vectors', ld.get('vectors'), None, 'LOADed vectors')
add('MemStore vectors', st.get('vectors'), None)
ndg = float(mod.get('diags', 0)) or None
if 'O_diag' not in mod and os.environ.get('CALIB_CFG'):   # the report does not list the parameters: O_diag from the configuration file
    for l in open(os.environ['CALIB_CFG']):
        if l.split('#')[0].strip().startswith('O_diag'): mod['O_diag'] = l.split('#')[0].split('=')[1].strip()
tdg = (M('diag_busy') - float(mod.get('O_diag', 0)) * (ndg or 0)) if M('diag_busy') is not None else None   # diag_busy = sum of (T_diag(w) + O_diag)
add('Diag compute cycles (all DIAGs)', dg.get('compute_cycles'), tdg, 'model: sum of T_diag(w) (diag_busy - O_diag per DIAG)')
add('Diag compute cycles / DIAG', (dg.get('compute_cycles', 0) / dg['diags']) if dg.get('diags') else None, (tdg / ndg) if (ndg and tdg is not None) else None, 'RTL average per DIAG')
add('Diag waits on CP', dg.get('wait_cp'), M('diag_wait_cp'), 'model: diag_wait_cp')
add('DIAGQ done (Diag END)', dg.get('t_end'), M('diag_end'), 'model: last DIAG finished')
add('CP latency (last request -> CP), mean', (cp['sum_latency'] / cp['instructions']) if cp.get('instructions') else None, M('tail') and None, 'model L_rmw (configured in cyclemodel.cfg)')
print('model run: %s' % pre)
print('%-38s %12s %12s %9s   %s' % ('item', 'RTL', 'model', 'error', 'note'))
for n, a, b, note in rows:
    err = ('%+.1f%%' % (100.0 * (a - b) / b)) if (a is not None and b not in (None, 0)) else ''
    fmt = lambda v: '' if v is None else ('%.1f' % v if isinstance(v, float) and v != int(v) else '%d' % v)
    print('%-38s %12s %12s %9s   %s' % (n, fmt(a), fmt(b), err, note))
