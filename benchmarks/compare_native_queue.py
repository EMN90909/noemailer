#!/usr/bin/env python3
# SPDX-License-Identifier: MIT OR Apache-2.0
"""Compare baseline and candidate native SQLite libraries on local storage.

Build each revision using scripts/build-native-queue.sh, then run:
  python3 benchmarks/compare_native_queue.py OLD.so NEW.so
No SMTP traffic. Each sample uses a fresh database with unchanged WAL/FULL.
"""
import ctypes as C
import pathlib
import tempfile
import sqlite3
import time
import statistics
import sys

P,Z,I,H = C.c_void_p,C.c_size_t,C.c_int,C.c_ssize_t
if len(sys.argv)!=3:
    raise SystemExit("usage: compare_native_queue.py BASELINE.so CANDIDATE.so")
libs={}
for name,path in zip(("old","new"),sys.argv[1:]):
    l=C.CDLL(str(pathlib.Path(path).resolve()))
    for fn,args,ret in [
        ("Open",[P,Z],H),("Close",[H],I),("Enqueue",[H,P,Z,P,Z,P,Z,P],I)
    ]:
        f=getattr(l,"noemailerQueue"+fn)
        f.argtypes,f.restype=args,ret
    libs[name]=l

for retained in (0,8000):
    results={x:[] for x in ("old","new")}
    for i in range(3):
        for name in (("old","new") if i%2==0 else ("new","old")):
            l=libs[name]
            with tempfile.TemporaryDirectory() as tmp:
                path=str(pathlib.Path(tmp)/"q.db")
                p=path.encode()
                h=l.noemailerQueueOpen(p,len(p))
                assert h>0
                try:
                    with sqlite3.connect(path) as db:
                        db.executemany(
                            "INSERT INTO native_mail_jobs(id,sender,recipient,mime,due,state) VALUES(?,?,?,?,0,2)",
                            ((f"{j:032x}","a@example.test","b@example.test",b"x"*1024) for j in range(retained))
                        )
                    a,b,msg=b"a@example.test",b"b@example.test",b"x"*1024
                    out=C.create_string_buffer(32)
                    N=500
                    lat=[]
                    start=time.perf_counter()
                    for _ in range(N):
                        t0=time.perf_counter()
                        assert l.noemailerQueueEnqueue(h,a,len(a),b,len(b),msg,len(msg),out)==1
                        lat.append((time.perf_counter()-t0)*1000)
                    elapsed=time.perf_counter()-start
                    results[name].append((N/elapsed,statistics.median(lat),sorted(lat)[474]))
                finally:
                    assert l.noemailerQueueClose(h)==1
    for name,rows in results.items():
        print(retained,name,"median of 3: ops/s, p50 ms, p95 ms",
              *[round(statistics.median(x),3) for x in zip(*rows)])
