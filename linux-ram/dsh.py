#!/usr/bin/env python3
"""Run a shell command on the dongle over its USB serial port: dsh.py 'cmd' [timeout_s]"""
import os,sys,time,termios,tty,select,glob
dev=(glob.glob("/dev/cu.usbmodembc0001*") or sys.exit("dongle serial not found"))[0]
fd=os.open(dev,os.O_RDWR|os.O_NOCTTY|os.O_NONBLOCK); tty.setraw(fd)
def rd(t,until=None):
    b=b"";e=time.time()+t
    while time.time()<e:
        if select.select([fd],[],[],0.1)[0]:
            try: b+=os.read(fd,4096)
            except BlockingIOError: pass
        if until and until in b: break
    return b
os.write(fd,b"\x03\n"); rd(0.5)
os.write(b"" and fd or fd,b"stty -echo 2>/dev/null\n"); rd(0.3)
cmd=sys.argv[1]; T=float(sys.argv[2]) if len(sys.argv)>2 else 10
os.write(fd,(cmd+"; echo __EN''D__$?\n").encode())
o=rd(T,b"__END__").decode(errors="replace").replace("\r","")
o+=rd(0.2).decode(errors="replace").replace("\r","") if "__END__" in o else "\n[TIMEOUT]"
print(o)
