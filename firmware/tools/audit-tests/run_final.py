from pathlib import Path
import subprocess,sys,os
r=Path(__file__).resolve().parents[2];t=Path(__file__).resolve().parent;out=t/'build';out.mkdir(exist_ok=True)
subprocess.run([sys.executable,str(t/'generate_final.py')],check=True)
for opt in ['-O0','-O2']:
 flags=['gcc',opt,'-std=gnu11','-Wall','-Wextra','-Werror','-g','-fsanitize=address,undefined','-fno-sanitize-recover=all','-fno-pie','-no-pie','-pthread','-ffunction-sections','-fdata-sections','-Wl,--gc-sections','-I'+str(t/'stubs'),'-I'+str(r/'tools/host-tests/stubs'),'-I'+str(r/'components/stratum/include'),'-I'+str(r/'main')]
 tests=[('hash_final',[t/'test_hash_final.c',t/'legacy_constructor.c',r/'components/stratum/mining.c',r/'components/stratum/mining_target.c',r/'components/stratum/utils.c',r/'components/stratum/version_mask.c'],['-Wl,--wrap=midstate_sha256_bin','-lcrypto','-lm']),('timing',[t/'timing.c',r/'components/stratum/stratum_format.c'],[]),('binding',[t/'binding.c'],[]),('epoch_queue',[t/'test_epoch_queue.c',r/'components/stratum/stratum_v1_transport.c',r/'main/work_queue.c'],[])]
 tests.append(('job_generation',[t/'job_generation.c',r/'components/stratum/mining.c',r/'components/stratum/mining_target.c',r/'components/stratum/utils.c',r/'components/stratum/version_mask.c',r/'components/stratum/stratum_v1_transport.c'],['-lcrypto','-lm']))
 for name,sources,libs in tests:
  target=out/(name+opt);subprocess.run(flags+list(map(str,sources))+libs+['-o',str(target)],check=True)
  p=subprocess.run([str(target)],env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'},capture_output=True,text=True);print(opt,name,p.stdout,p.stderr,flush=True);assert p.returncode==0
print('PASS five final-release harnesses at O0 and O2 with ASan/UBSan.')
