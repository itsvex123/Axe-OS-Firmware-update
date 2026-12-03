import argparse,json,os,re,subprocess,time
from pathlib import Path
p=argparse.ArgumentParser();p.add_argument('--qemu',type=Path,required=True);p.add_argument('--build',type=Path,required=True);p.add_argument('--evidence',type=Path,required=True);p.add_argument('--library-dir',type=Path);a=p.parse_args();a.evidence.mkdir(parents=True,exist_ok=True)
cfg=json.loads((a.build/'flasher_args.json').read_text());size=int(cfg['flash_settings']['flash_size'].removesuffix('MB'))*1024*1024;image=bytearray(b'\xff'*size);regions=[]
for addr,name in cfg['flash_files'].items():
 offset=int(addr,0);data=(a.build/name).read_bytes();end=offset+len(data);assert end<=size and all(end<=lo or offset>=hi for lo,hi in regions);image[offset:end]=data;regions.append((offset,end))
flash=a.build/'flash_image.bin';flash.write_bytes(image);uart=a.evidence/'qemu-uart.log';uart.write_text('');env=dict(os.environ)
if a.library_dir:env['LD_LIBRARY_PATH']=str(a.library_dir)
cmd=[str(a.qemu),'-machine','esp32s3','-display','none','-monitor','none','-no-reboot','-drive','file='+str(flash)+',if=mtd,format=raw','-m','4','-serial','file:'+str(uart)]
with (a.evidence/'qemu-launch.log').open('w') as log:
 proc=subprocess.Popen(cmd,stdout=log,stderr=subprocess.STDOUT,env=env)
 try:
  deadline=time.monotonic()+55
  while time.monotonic()<deadline:
   s=uart.read_text(errors='replace');m=re.search(r'(\d+) Tests (\d+) Failures (\d+) Ignored',s)
   if m and 'Returned from app_main' in s:
    assert int(m[1])>=99 and m[2]=='0' and m[3]=='0';assert 'abort()' not in s and 'Guru Meditation' not in s;assert 'fresh' in s.lower();print('PASS',m.group(0),'; clean app_main return; emulator stopped by runner.');break
   if proc.poll() is not None:raise RuntimeError('Early emulator exit: '+s[-2000:])
   time.sleep(.1)
  else:raise RuntimeError('No successful test summary/return: '+s[-1000:])
 finally:
  if proc.poll() is None:proc.terminate()
  try:proc.wait(timeout=3)
  except subprocess.TimeoutExpired:proc.kill();proc.wait()
