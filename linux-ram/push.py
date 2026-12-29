#!/usr/bin/env python3
"""push.py LOCAL REMOTE : copy a file to the dongle's RAM over the USB network, verified by md5"""
import socket,sys,subprocess,hashlib,os,time
l,r=sys.argv[1:3]; d=open(l,"rb").read(); n=os.path.join(os.path.dirname(os.path.abspath(__file__)),"dnet.py")
run=lambda c:subprocess.run([sys.executable,n,c,"10"],capture_output=True,text=True).stdout
run(f"(nc -l -p 9002 > {r} 2>/dev/null </dev/null &)"); time.sleep(.3)
s=socket.create_connection(("192.168.77.1",9002),5); s.settimeout(60); s.sendall(d); s.shutdown(1)
try: s.recv(1)
except OSError: pass
ok=hashlib.md5(d).hexdigest() in run(f"md5sum {r}"); print("push",l,"OK" if ok else "FAILED"); sys.exit(not ok)
