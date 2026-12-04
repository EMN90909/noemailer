# SPDX-License-Identifier: MIT OR Apache-2.0
"""PostgreSQL queue with atomic cross-host claims. Use a dedicated database."""
from contextlib import contextmanager
import time
import uuid
if __package__:
    from .delivery_queue import DeliveryQueue, SCHEMA
else:
    from delivery_queue import DeliveryQueue, SCHEMA
if __package__:
    from .smtp_transport import Message
else:
    from smtp_transport import Message

class Connection:
    def __init__(self, db):
        self.db=db
    def execute(self,sql,args=()):
        return self.db.execute(sql.replace("?","%s"),args)
    def executemany(self,sql,args):
        with self.db.cursor() as cur:
            cur.executemany(sql.replace("?","%s"),args)

class PostgresQueue(DeliveryQueue):
    def __init__(self,dsn,max_jobs=10000,max_bytes=512*1024*1024,max_attempts=8):
        if not 1<=max_jobs<=1000000 or max_bytes<25*1024*1024 or not 1<=max_attempts<=30:
            raise ValueError("invalid queue limits")
        self.dsn=dsn
        self.max_jobs,self.max_bytes,self.max_attempts=max_jobs,max_bytes,max_attempts
        with self.transaction() as db:
            for statement in SCHEMA.replace("BLOB","BYTEA").replace("REAL","DOUBLE PRECISION").split(";"):
                if statement.strip():
                    db.execute(statement)
    @contextmanager
    def connection(self):
        import psycopg
        with psycopg.connect(self.dsn,connect_timeout=5,autocommit=True,
                             options="-c statement_timeout=15000 -c lock_timeout=10000") as db:
            yield Connection(db)
    @contextmanager
    def transaction(self):
        with self.connection() as db:
            with db.db.transaction():
                yield db
    def lock_quota(self,db):
        db.execute('SELECT pg_advisory_xact_lock(684902131)')
    def claim(self):
        token=uuid.uuid4().hex
        with self.transaction() as db:
            row=db.execute("""SELECT id,message,recipient,attempts FROM jobs
                WHERE state='pending' AND due<=extract(epoch from clock_timestamp())
                ORDER BY due,id FOR UPDATE SKIP LOCKED LIMIT 1""").fetchone()
            if row is None:
                return None
            jid,mid,target,attempts=row
            db.execute("""UPDATE jobs SET state='sending',attempts=attempts+1,token=?,
                updated=extract(epoch from clock_timestamp()) WHERE id=?""",(token,jid))
            sender,msgid,raw=db.execute("SELECT sender,message_id,data FROM messages WHERE id=?",(mid,)).fetchone()
        return jid,token,attempts+1,Message(sender,(target,),msgid,bytes(raw))
    def recover_stopped_workers(self):
        # This requires every worker on every host to be stopped.
        return super().recover_stopped_workers()
