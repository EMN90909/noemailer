#!/usr/bin/env python3
# SPDX-License-Identifier: MIT OR Apache-2.0
"""Exercise the actual SQLite queue ABI against an existing database."""
import concurrent.futures
import ctypes as C
import pathlib
import sqlite3
import sys
import tempfile

lib = C.CDLL(str(pathlib.Path(sys.argv[1]).resolve()))
P, Z, I, H = C.c_void_p, C.c_size_t, C.c_int, C.c_ssize_t
for name, args, ret in [
    ("Open", [P,Z], H), ("Close", [H], I),
    ("Enqueue", [H,P,Z,P,Z,P,Z,P], I),
    ("Claim", [H,P,P,P,Z,P,Z,P,Z,P], I),
    ("Finish", [H,P,P,I,I,I], I),
]:
    fn = getattr(lib,"noemailerQueue"+name)
    fn.argtypes, fn.restype = args, ret
openq, closeq = lib.noemailerQueueOpen, lib.noemailerQueueClose
enqueue, claim, finish = lib.noemailerQueueEnqueue, lib.noemailerQueueClaim, lib.noemailerQueueFinish
a, b, msg = b"a@example.test", b"b@example.test", b"From: a@example.test\r\n\r\nhello\r\n"

with tempfile.TemporaryDirectory() as tmp:
    path = str(pathlib.Path(tmp)/"queue.sqlite")
    raw = path.encode()
    with sqlite3.connect(path) as db:
        db.execute("CREATE TABLE native_mail_jobs(id TEXT PRIMARY KEY,sender TEXT NOT NULL,recipient TEXT NOT NULL,mime BLOB NOT NULL,state INTEGER NOT NULL DEFAULT 0 CHECK(state BETWEEN 0 AND 4),attempts INTEGER NOT NULL DEFAULT 0,due INTEGER NOT NULL,token TEXT,code INTEGER)")
        db.execute("INSERT INTO native_mail_jobs(id,sender,recipient,mime,due) VALUES(?,?,?,?,0)", ("0"*32,a.decode(),b.decode(),msg))
    def check(expected):
        with sqlite3.connect(path) as db:
            usage = db.execute("SELECT jobs,bytes FROM native_mail_usage WHERE singleton=1").fetchone()
            actual = db.execute("SELECT count(*),coalesce(sum(length(mime)),0) FROM native_mail_jobs").fetchone()
            assert usage == actual == expected, (usage,actual,expected)
    def open_handle():
        h = openq(raw,len(raw))
        assert h > 0
        return h
    # Concurrent first opens must migrate the pre-existing row once.
    def produce(_):
        h = open_handle()
        try:
            for _ in range(50):
                assert enqueue(h,a,len(a),b,len(b),msg,len(msg),C.create_string_buffer(32)) == 1
        finally:
            assert closeq(h)==1
    with concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool:
        list(pool.map(produce,range(4)))
    check((201,201*len(msg)))
    h = open_handle()
    job, token = C.create_string_buffer(32), C.create_string_buffer(32)
    sender, recipient, mime = C.create_string_buffer(254), C.create_string_buffer(254), C.create_string_buffer(2048)
    lens = (Z*4)()
    assert claim(h,job,token,sender,254,recipient,254,mime,2048,lens)==1
    assert mime.raw[:lens[2]] == msg
    assert finish(h,job,b"x"*32,2,250,0)==-1
    assert finish(h,job,token,2,250,0)==1
    check((201,201*len(msg)))
    with sqlite3.connect(path) as db:
        db.execute("UPDATE native_mail_jobs SET mime=? WHERE id=?", (b"x",job.raw.decode()))
    check((201,200*len(msg)+1))
    with sqlite3.connect(path) as db:
        db.execute("DELETE FROM native_mail_jobs WHERE id=?", (job.raw.decode(),))
    check((200,200*len(msg)))
    # Capacity test without sending any email or allocating 512 MiB.
    with sqlite3.connect(path) as db:
        db.executemany("INSERT INTO native_mail_jobs(id,sender,recipient,mime,due) VALUES(?,?,?,?,0)", ((f"fixture-{i}",a.decode(),b.decode(),b"x") for i in range(9800)))
    check((10000,200*len(msg)+9800))
    assert enqueue(h,a,len(a),b,len(b),msg,len(msg),C.create_string_buffer(32))==-1
    check((10000,200*len(msg)+9800))
    with sqlite3.connect(path) as db:
        db.execute("DELETE FROM native_mail_jobs WHERE id='fixture-0'")
    assert enqueue(h,a,len(a),b,len(b),msg,len(msg),C.create_string_buffer(32))==1
    check((10000,201*len(msg)+9799))
    assert closeq(h)==1
    h=open_handle()
    assert closeq(h)==1
    check((10000,201*len(msg)+9799))
print("Native queue accounting PASS: migration, concurrency, fencing, retained quotas, deletion, update and reopen")
