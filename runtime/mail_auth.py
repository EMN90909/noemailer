# SPDX-License-Identifier: MIT OR Apache-2.0
"""Inbound authentication advisory. Strict alignment only; never trust inbound Authentication-Results."""
from email.parser import BytesParser
from email import policy
import re
import ipaddress

def domain(s):
    d=s.rstrip(".").encode("idna").decode("ascii").lower()
    if not re.fullmatch(r"[a-z0-9-]+(?:\.[a-z0-9-]+)+",d):
        raise ValueError("invalid domain")
    return d

def tags(data):
    result={}
    for field in data.split(";"):
        if not field.strip():
            continue
        k,sep,v=field.strip().partition("=")
        if not sep or k in result:
            raise ValueError("malformed tags")
        result[k.strip()]=v.strip()
    return result

def evaluate(raw,peer,sender,helo):
    import dkim, spf, dns.resolver
    ipaddress.ip_address(peer)
    msg=BytesParser(policy=policy.default).parsebytes(raw,headersonly=True)
    fields=msg.get_all("From",[])
    if len(fields)!=1 or len(fields[0].addresses)!=1:
        return {"dmarc":"permerror","reason":"invalid From"}
    author=domain(fields[0].addresses[0].domain)
    envelope_domain=domain(sender.rsplit("@",1)[1] if sender else helo)
    try:
        result, explanation=spf.check2(i=peer,s=sender or "postmaster@"+envelope_domain,h=helo,querytime=10)
    except Exception:
        result="temperror"
    verified=[]
    signatures=msg.get_all("DKIM-Signature",[])
    for i,header in enumerate(signatures[:8]):
        try:
            d=domain(tags(str(header))["d"])
            if dkim.DKIM(raw,minkey=1024,timeout=3).verify(idx=i):
                verified.append(d)
        except Exception:
            continue
    resolver=dns.resolver.Resolver()
    resolver.lifetime=4
    try:
        records=["".join(x.decode("ascii") for x in item.strings) for item in resolver.resolve("_dmarc."+author,"TXT")]
        records=[r for r in records if r.startswith("v=DMARC1;")]
        if len(records)!=1:
            return {"spf":result,"dkim":verified,"dmarc":"none" if not records else "permerror"}
        record=tags(records[0])
        if record.get("p") not in ("none","quarantine","reject"):
            return {"spf":result,"dkim":verified,"dmarc":"permerror"}
        aligned=(result=="pass" and envelope_domain==author) or author in verified
        # Exact alignment is a valid pass for both strict and relaxed modes.
        # Failure is conclusive only if both requested strict alignment; no PSL fallback.
        state="pass" if aligned else ("fail" if record.get("aspf")=="s" and record.get("adkim")=="s" and result!="temperror" and not signatures else "indeterminate")
        return {"spf":result,"dkim":verified,"dmarc":state,"policy":record["p"],"alignment":"exact-only"}
    except (dns.resolver.NXDOMAIN,dns.resolver.NoAnswer):
        return {"spf":result,"dkim":verified,"dmarc":"indeterminate","reason":"organizational-domain discovery not implemented"}
    except Exception:
        return {"spf":result,"dkim":verified,"dmarc":"temperror"}
