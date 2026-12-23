from gamma_compare import analyze, report
from tempfile import TemporaryDirectory
from pathlib import Path
def sample(i):
    return f'I ({i*120000}) statistics_task: BM1370 sample active=1 usable=1 GH/s=1250 HW_pct=2 board_W=24.5 ASIC_C=53 VR_C=60 PLL_MHz=625 mV=1150 fan_rpm=5000'
raw='\n'.join(map(sample,range(1,32)))
assert analyze(raw)[1]==(31,20,1225)
for bad in [raw.replace('HW_pct=2','HW_pct=nan',1),raw.replace('usable=1','usable=0',1),raw.replace('PLL_MHz=625','PLL_MHz=600',1),raw.replace('(360000)','(1000)'),raw.replace('board_W=24.5','board_W=0'),raw+'\nNonce to socket: failed=1',raw.replace('mV=1150','mV=1050',1),raw[:500],raw+'\n'+raw]:
    assert analyze(bad)[1] is None
with TemporaryDirectory() as td:
    a,b=Path(td)/'A',Path(td)/'B'
    a.write_text(raw); b.write_text(raw.replace('1250 HW','1300 HW').replace('24.5 ASIC','29 ASIC'))
    assert 'Lowest board J/TH: A' in report([a,b]) and 'Highest effective GH/s: B' in report([a,b])
    b.write_text(raw+'\n'+sample(32))
    assert 'No ranking' in report([a,b])
print('12 checks passed')
