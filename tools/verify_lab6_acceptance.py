import pathlib,subprocess,selectors,time,re,tempfile,shutil
root=pathlib.Path(__file__).resolve().parents[1]/'os-kernel'
out=root/'doc/lab6';out.mkdir(exist_ok=True)
scratch=tempfile.TemporaryDirectory(prefix='lab6-disposable-')
disk=pathlib.Path(scratch.name)/'fs.img'
shutil.copyfile(root/'fs.img',disk)
p=subprocess.Popen(['qemu-system-riscv64','-machine','virt','-bios','none','-kernel','kernel/kernel','-nographic','-global','virtio-mmio.force-legacy=false','-drive','file='+str(disk)+',if=none,format=raw,id=x0','-device','virtio-blk-device,drive=x0,bus=virtio-mmio-bus.0'],cwd=root,stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=subprocess.STDOUT)
sel=selectors.DefaultSelector();sel.register(p.stdout,selectors.EVENT_READ)
log=(out/'acceptance.log').open('w');buf=''
def wait(pattern,start=0,timeout=120):
 global buf
 end=time.monotonic()+timeout
 while time.monotonic()<end:
  if re.search(pattern,buf[start:]):return buf[start:]
  for key,_ in sel.select(.2):
   s=key.fileobj.read1(8192).decode(errors='replace');buf+=s;log.write(s);log.flush()
   if 'panic' in s:raise RuntimeError(buf[-2000:])
 raise RuntimeError('timeout '+pattern+'\n'+buf[-2000:])
def cmd(c,pattern=None,timeout=120):
 start=len(buf);p.stdin.write((c+'\n').encode());p.stdin.flush();s=wait(r'sh> ',start,timeout)
 if pattern and not re.search(pattern,s):raise RuntimeError(c+' failed\n'+s)
 if 'FAIL' in s:raise RuntimeError(s)
 print(c+': PASS',flush=True);return s
try:
 wait('sh> ')
 for c,pat in [('echo hi','T5-3 PASS'),('fstest','fstest PASS'),('fsstress','T1 PASS'),('zerocopy','T5-1 PASS'),('cowpair','T5-2 PASS'),('cowtest','cowtest PASS'),('badaccess','TEST-3b PASS'),('selftest3','SELFTEST-3b PASS'),('memcap','TEST-4 PASS'),('bench','PASS: bench')]:cmd(c,pat,240)
 for stage in range(6):
  cmd('crashtest '+str(stage))
  expected='OLD-CONTENT' if stage<3 else 'STAGE-'+str(stage)+'-COMMITTED'
  cmd('cat crashfile',expected)
 print('ALL PASS',flush=True)
finally:
 p.terminate();p.wait(timeout=5);log.close()
