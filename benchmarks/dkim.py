# SPDX-License-Identifier: MIT OR Apache-2.0
import pathlib, tempfile, subprocess, time, statistics
binary=pathlib.Path(__file__).resolve().parents[1]/"build/noemailer-dkim"
raw=b"From: a@example.com\r\nTo: b@example.com\r\nSubject: test\r\n\r\nhello\r\n\r\n"
with tempfile.TemporaryDirectory() as tmp:
 key=pathlib.Path(tmp)/"key.pem"
 subprocess.run(["openssl","genpkey","-algorithm","RSA","-pkeyopt","rsa_keygen_bits:2048","-out",str(key)],check=True,stderr=subprocess.DEVNULL)
 times=[]
 for _ in range(100):
  t=time.perf_counter()
  subprocess.run([str(binary),"example.com","s1",str(key)],input=raw,stdout=subprocess.DEVNULL,check=True)
  times.append((time.perf_counter()-t)*1000)
 print("samples",len(times),"bytes",len(raw),"mean_ms",statistics.mean(times),"p50_ms",statistics.median(times),"p95_ms",sorted(times)[94],"ops_sec",100/(sum(times)/1000))
