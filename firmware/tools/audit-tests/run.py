from pathlib import Path
import os,subprocess,sys
r=Path(__file__).resolve().parents[2];t=Path(__file__).resolve().parent;out=t/'build';out.mkdir(exist_ok=True)
subprocess.run([sys.executable,str(t/'generate.py')],check=True)
cjson=Path(os.environ.get('VEX_CJSON_DIR',r/'managed_components/espressif__cjson/cJSON'));
if not all((cjson/f).is_file() for f in ['cJSON.c','cJSON.h']): raise SystemExit('Missing cJSON source; run idf.py reconfigure or set VEX_CJSON_DIR to pinned cJSON source directory.')
env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'}
for opt in ['-O0','-O2']:
 flags=['gcc',opt,'-std=gnu11','-Wall','-Wextra','-Werror','-g','-fsanitize=address,undefined','-fno-sanitize-recover=all','-fno-pie','-no-pie','-ffunction-sections','-fdata-sections','-Wl,--gc-sections','-I'+str(t/'stubs'),'-I'+str(r/'tools/host-tests/stubs'),'-I'+str(r/'components/stratum/include'),'-I'+str(cjson)]
 cases=[('coinbase',[t/'test_coinbase.c',r/'components/stratum/mining.c'],['-lcrypto']),('parser',[t/'parser.c',cjson/'cJSON.c'],['-lm']),('format',[t/'test_format.c',r/'components/stratum/stratum_format.c',cjson/'cJSON.c'],[])]
 cases += [(n,[t/(n+'.c')],['-lm']) for n in ['decoder','tach','fan','power_transition','ota']]
 for name,src,libs in cases:
  target=out/(name+opt);subprocess.run(flags+list(map(str,src))+libs+['-o',str(target)],check=True)
  result=subprocess.run([str(target)],env=env,capture_output=True,text=True);print(opt,name,result.stdout,result.stderr,flush=True);assert result.returncode==0,(name,result.returncode)
print('PASS: 8 focused harnesses at O0 and O2. External hardware/network boundaries are mocked.')
