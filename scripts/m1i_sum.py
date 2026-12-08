import math, re, openpyxl
D='/data/home/xuxin/supernode_lu'
MATS="add20 ACTIVSg2000 sherman3 Pd flowmeter5 pesa tuma2 mult_dcop_03 poli4 onetone2 rajat26 thermomech_dK mc2depi".split()
CIR=['add20','mult_dcop_03','onetone2','rajat26','pesa']
def kv(p):
    d={}
    for l in open(p):
        if '=' in l: k,v=l.strip().split('=',1); d[k]=v
    return d
b6={}
for l in open(f'{D}/board_m0_link6_20261207_2203/board.log'):
    m=re.search(r'\] (\S+) ls: PASS cycles (\d+) wall ([\d.]+)\s+([\d.]+)',l)
    if m: b6[m[1]]=(int(m[2]),float(m[4]))
ws=openpyxl.load_workbook(D+'/15矩阵_FLUME_CPU(ThinkStation)_GPU求解器对比.xlsx',data_only=True).worksheets[0]
rows=list(ws.iter_rows(values_only=True)); grp=None; cols={}
for i,h in enumerate(rows[0]):
    if h: grp=h
    cols[i]=grp
fl={}
for r in rows[2:]:
    if r[0]:
        for i in cols:
            if cols[i]=='FLUME（方案A）' and rows[1][i] and 'ms' in str(rows[1][i]) and r[i] is not None: fl[r[0]]=float(r[i])
geo=lambda xs: math.exp(sum(map(math.log,xs))/len(xs))
def get(tag,m):
    ref=int(kv(f'{D}/m1i/{m}_K1ref.txt')['total']); d=kv(f'{D}/m1i/{m}_{tag}.txt'); return b6[m][0]*int(d['total'])/ref, d
def fit(d):
    K=int(d['K']); return sum(int(d[f'c{k}.overflow']) for k in range(K)), sum(int(d[f'c{k}.too_big']) for k in range(K)), max(int(d[f'c{k}.pool_peak']) for k in range(K)), int(d['c0.pool_cap']), sum(int(d[f'c{k}.blocks']) for k in range(K))
def ms(c,m,f): return (c/f + (b6[m][1]-b6[m][0]/218.0))/1000
print('## 大矩阵与容量'); 
for m in ['thermomech_dK','mc2depi','onetone2']:
    for t in ['K4o_old','K4o','sel1','S1o','S1sel']:
        c,d=get(t,m); ov,tb,pk,cap,nb=fit(d); print(f'{m:14s} {t:9s} cycles {c/1e6:9.2f}M overflow {ov} too_big {tb} peak {pk} cap {cap} blocks {nb}  ({c/b6[m][0]:.3f} x link6)')
print('\n## 相对 K4 原版（旧容量）与 ÷FLUME A')
print('| 配置 | 电路 相对K4原版旧容量 | 13个 | 电路 相对M0 link6 | 13个 | ÷FLUME 电路 230/250 | ÷FLUME 13个 230/250 |')
for t in ['K4o_old','K4o','K4o_fsb','sel1_old','sel1','sel1_fsb','sel2','sel2_fsb']:
    rc=geo([get(t,m)[0]/get('K4o_old',m)[0] for m in CIR]); ra=geo([get(t,m)[0]/get('K4o_old',m)[0] for m in MATS])
    r6c=geo([get(t,m)[0]/b6[m][0] for m in CIR]); r6a=geo([get(t,m)[0]/b6[m][0] for m in MATS])
    f=lambda sel,F: geo([ms(get(t,m)[0],m,F)/fl[m] for m in sel])
    print(f'| {t} | {rc:.3f} | {ra:.3f} | {r6c:.3f} | {r6a:.3f} | {f(CIR,230):.2f} / {f(CIR,250):.2f} | {f(MATS,230):.2f} / {f(MATS,250):.2f} |')
print('\n## FETCH 进源缓冲（相对不进）')
for a,b in [('sel1_fsb','sel1'),('sel2_fsb','sel2'),('K4o_fsb','K4o')]:
    r=[get(a,m)[0]/get(b,m)[0] for m in MATS]; print(a, f'circuit {geo([get(a,m)[0]/get(b,m)[0] for m in CIR]):.4f} all13 {geo(r):.4f} min {min(r):.4f} ({MATS[r.index(min(r))]}) max {max(r):.4f}')
print('\n## 每个矩阵 sel1（相对 link6 板上拍数）')
print(' '.join(f"{m}:{get('sel1',m)[0]/b6[m][0]:.3f}" for m in MATS))
