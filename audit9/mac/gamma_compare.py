"""Local Gamma 601 log comparison, Python 3.9+. No network or device writes."""
import math, re, statistics, sys
from pathlib import Path

def analyze(raw):
    rows, sends, handoffs, stale, failures = [], [], [], 0, 0
    for line in re.sub(r'\x1b\[[0-9;]*m', '', raw).splitlines():
        stale += 'Share rejected: stale-share' in line
        if 'Nonce to socket:' in line or 'Fresh work handoff:' in line:
            match = re.search(r'n=(\d+) p50<=(\d+)us p99<=(\d+)us', line)
            if match:
                (sends if 'Nonce to socket:' in line else handoffs).append(tuple(map(int,match.groups())))
            failures = max([failures]+[int(x) for x in re.findall(r'(?:failed|timeout|admission_fail|candidate_fail|lifetime_discard)=(\d+)',line)])
        if 'BM1370 sample ' not in line: continue
        stamp = re.search(r'\((\d+)\)',line)
        fields = dict(re.findall(r'([\w/]+)=(\S+)',line))
        try:
            if not stamp or fields.get('usable')!='1' or fields.get('active')!='1': raise ValueError
            vals=[float(fields[k]) for k in ('GH/s','HW_pct','board_W','ASIC_C','VR_C','PLL_MHz','mV','fan_rpm')]
            if not all(map(math.isfinite,vals)): raise ValueError
            h,e,w,a,v,f,m,r=vals
            if min(h,w,a,v,f,m,r)<=0 or not 0<=e<100: raise ValueError
            rows.append((int(stamp[1]),h*(1-e/100),w,e,a,v,f,m,r))
        except (KeyError,ValueError): rows.append(None)
    out=[f'Stale rejections logged: {stale}. Sender fault counters: '+('nonzero' if failures else 'none seen')]
    for title,data in [('Local send',sends),('Fresh work',handoffs)]:
        if data:
            med=lambda i:statistics.median(x[i] for x in data)/1000
            out.append(f'{title}: n={sum(x[0] for x in data)}, median window p50/p99 bounds {med(1):.3f}/{med(2):.3f} ms')
    if not rows: return out+['No BM1370 samples. Cannot rank.'],None
    if None in rows or len(rows)<31 or failures:
        return out+['Unusable sample, sender fault or less than 31 samples. Cannot rank.'],None
    t,h,w,e,a,v,f,m,r=zip(*rows)
    if any(not 119000<=y-x<=125000 for x,y in zip(t,t[1:])) or max(f)-min(f)>0.1 or max(m)-min(m)>30:
        return out+['Gap, restart or changing clock/voltage. Split the log. Cannot rank.'],None
    mean=statistics.mean
    jt=1000*sum(w)/sum(h)
    out+= [f'{len(h)} samples | {mean(f):.2f} MHz | measured {mean(m):.0f} mV | {mean(r):.0f} RPM',
           f'Effective {mean(h):.1f} GH/s | HW {mean(e):.3f}% | {mean(w):.2f} board W | {jt:.3f} board J/TH',
           f'Sampled peaks ASIC {max(a):.1f} C, VR {max(v):.1f} C']
    return out,(len(h),jt,mean(h))

def report(paths):
    out=[]; scores=[]
    for p in paths:
        lines,score=analyze(Path(p).read_text(errors='replace'))
        out.extend([Path(p).name,*lines,''])
        scores.append(score)
    if len(paths)>1 and all(scores) and len({s[0] for s in scores})==1:
        for label,key in [('Lowest board J/TH',lambda s:s[1]),('Highest effective GH/s',lambda s:-s[2])]:
            best=min(map(key,scores))
            out.append(label+': '+', '.join(Path(p).name for p,s in zip(paths,scores) if key(s)==best))
    elif len(paths)>1: out.append('No ranking: supply equal counts of valid samples.')
    return '\n'.join(out+['Estimates from periodic readings, not wall energy or pool credit. Match ambient, fan, pool and warm-up.'])

if __name__=='__main__':
    if len(sys.argv)>1: print(report(sys.argv[1:]))
    else:
        import tkinter as tk
        from tkinter import filedialog,messagebox
        root=tk.Tk();root.withdraw()
        paths=filedialog.askopenfilenames(title='Select warmed-up Bitaxe logs')
        if paths: messagebox.showinfo('VEX Gamma comparison',report(paths))
