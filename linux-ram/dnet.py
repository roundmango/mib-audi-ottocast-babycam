#!/usr/bin/env python3
"""Run a command on the dongle over USB-network telnet: dnet.py 'cmd' [timeout]"""
import socket,sys,time,re
cmd=sys.argv[1]; t=float(sys.argv[2]) if len(sys.argv)>2 else 10
s=socket.create_connection(("192.168.77.1",23),5); s.settimeout(0.3)
buf=b""; end=time.time()+t; sent=False; start=time.time()
def rx():
    try: d=s.recv(65536)
    except socket.timeout: return None
    if not d: return "EOF"
    out=b""; i=0
    while i<len(d):
        if d[i]==255 and i+2<len(d):
            c,o=d[i+1],d[i+2]
            if c in(251,252): s.sendall(bytes([255,254,o]))
            elif c in(253,254): s.sendall(bytes([255,252,o]))
            i+=3
        else: out+=d[i:i+1]; i+=1
    return out
rc=124
while time.time()<end:
    d=rx()
    if d=="EOF": break
    if d: buf+=d
    if not sent and b'# \x1b[6n' in buf:
        buf=b""; s.sendall(b"cd /; stty -echo 2>/dev/null; echo __BE''GIN__; { "+cmd.encode()+b"\n}; echo __E''ND__$?\n"); sent=True
    m=re.search(rb"__END__(\d+)",buf)
    if m: rc=int(m[1]); break
o=buf.decode(errors="replace").replace("\r","")
print(re.sub(r"__END__\d+[\s\S]*","",o.split("__BEGIN__")[-1]).strip())
if rc==124: print("[dnet: no end marker, timed out or connection dropped]")
sys.exit(rc)
