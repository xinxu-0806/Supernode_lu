#!/usr/bin/env python3
"""collect.py BUILD_DIR : L_exec and timing of a tapa synth run of m0.cpp (docs/M0_STOP_C_REPORT.md). Prints one line.
 L_exec = pipeline stages between the data read of an ArrayExec beat (src0) and its write into the pool (wr0): read from the generated RTL (ap_enable_reg_pp0_iterN of the stream signals).
 depth  = Depth of the EXEC loop (HLS log); clock = largest EstimatedClockPeriod of any task; area = HLS estimate (report.json)."""
import json, re, sys, glob, os
b = sys.argv[1]; w = b + '/tapa_work'
def stage(sig):
    f = glob.glob(w + '/rtl/ArrayExec_ArrayExec_Pipeline_EXEC.v')
    if not f: return None
    t = open(f[0]).read()
    m = re.search(r'always @ \(\*\) begin\s*if \(\(([^;]*?)\)\) begin\s*' + sig + r' = 1\'b1;', t, re.S)
    if not m: return None
    it = re.findall(r'ap_enable_reg_pp0_iter(\d+) == 1\'b1', m.group(1))
    return int(it[0]) if it else None
log = w + '/hls/ArrayExec/project/vitis_hls.log'
depth = None
if os.path.exists(log):
    m = re.search(r"Final II = (\d+), Depth = (\d+), loop 'EXEC'", open(log).read())
    if m: depth = (int(m.group(1)), int(m.group(2)))
rd, wr = stage('src0_s_read'), stage('wr0_s_write')
clk = {}
for x in glob.glob(w + '/hls/*/report/*_csynth.xml'):
    t = os.path.basename(os.path.dirname(os.path.dirname(x)))
    v = re.search(r'<EstimatedClockPeriod>([^<]*)', open(x).read())
    if v: clk[t] = max(clk.get(t, 0), float(v.group(1)))
worst = sorted(clk.items(), key=lambda kv: -kv[1])[:3]
area = json.load(open(w + '/report.json'))['area']['total'] if os.path.exists(w + '/report.json') else {}
arr = clk.get('ArrayExec')
print(os.path.basename(b), 'EXEC II/depth', depth, 'src_read_stage', rd, 'write_stage', wr, 'L_exec', (wr - rd) if (rd is not None and wr is not None) else None,
      'ArrayExec_clock', arr, 'worst', worst, 'DSP', area.get('DSP'))
