# SPDX-License-Identifier: MIT OR Apache-2.0
"""Benchmark native SQLite ABI via ctypes. Python is the measurement harness, not queue runtime."""
import ctypes as C,tempfile,pathlib,time,statistics,concurrent.futures,sqlite3
lib=C.CDLL(str(pathlib.Path(__file__).resolve().parents[1]/'build/libnoemailer_queue.so')); P=C.c_void_p; Z=C.c_size_t; I=C.c_int; H=C.c_ssize_t
for name,args,ret in [('Open',[P,Z],H),('Close',[H],I),('Enqueue',[H,P,Z,P,Z,P,Z,P],I),('Claim',[H,P,P,P,Z,P,Z,P,Z,P],I),('Finish',[H,P,P,I,I,I],I),('Recover',[H],I)]:
 f=getattr(lib,'noemailerQueue'+name);f.argtypes=args;f.restype=ret
openq=lib.noemailerQueueOpen;closeq=lib.noemailerQueueClose;enqueue=lib.noemailerQueueEnqueue;claim=lib.noemailerQueueClaim;finish=lib.noemailerQueueFinish
with tempfile.TemporaryDirectory() as tmp:
 path=str(pathlib.Path(tmp)/'q.sqlite').encode();h=openq(path,len(path));assert h>0
 msg=b'From: a@example.com\r\nTo: b@example.com\r\n\r\n'+b'x'*960+b'\r\n'; a=b'a@example.com';b=b'b@example.com';N=1000
 t0=time.perf_counter();et=[]
 for _ in range(N):
  t=time.perf_counter(); assert enqueue(h,a,len(a),b,len(b),msg,len(msg),C.create_string_buffer(32))==1;et.append((time.perf_counter()-t)*1000)
 print('enqueue',N/(time.perf_counter()-t0),'ops/sec p50',statistics.median(et),'p95',sorted(et)[949]);closeq(h)
 def worker(_):
  h=openq(path,len(path));assert h>0;out=[];job=C.create_string_buffer(32);token=C.create_string_buffer(32);sender=C.create_string_buffer(254);recipient=C.create_string_buffer(254);mime=C.create_string_buffer(2048);lengths=(Z*4)()
  while True:
   t=time.perf_counter();r=claim(h,job,token,sender,254,recipient,254,mime,2048,lengths)
   if r==0:break
   assert r==1 and mime.raw[:lengths[2]]==msg
   assert finish(h,job,token,2,250,0)==1;out.append((job.raw,(time.perf_counter()-t)*1000))
  closeq(h);return out
 t=time.perf_counter()
 with concurrent.futures.ThreadPoolExecutor(max_workers=8) as ex: rows=[r for batch in ex.map(worker,range(8)) for r in batch]
 elapsed=time.perf_counter()-t;lat=sorted(r[1] for r in rows);assert len(rows)==len({r[0] for r in rows})==N
 print('claim+finish',N/elapsed,'jobs/sec p50',statistics.median(lat),'p95',lat[949]);print('state',sqlite3.connect(path.decode()).execute('select state,count(*) from native_mail_jobs group by state').fetchall())
