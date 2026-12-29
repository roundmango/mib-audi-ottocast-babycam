#!/usr/bin/env python3
"""babycam_link.sh against a pretend car: modem interfaces, plugging, replugging, a refusing driver."""
import os,subprocess,sys,tempfile,time,shutil,json
from concurrent.futures import ThreadPoolExecutor
P=os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FAKE='''#!/usr/bin/env python3
import sys,os,json,fcntl
W=os.environ["FAKE"]; me=os.path.basename(sys.argv[0]); a=sys.argv[1:]
if me not in("cat","usb"): l=open(W+"/lock","w"); fcntl.flock(l,2)
s=json.load(open(W+"/s"))
def save():
    json.dump(s,open(W+"/s.t","w")); os.rename(W+"/s.t",W+"/s")
def show(n):
    i=s["ifs"][n]; print("%s: flags=8a43<UP,BROADCAST,RUNNING,ALLMULTI,SIMPLEX,MULTICAST> mtu 1500\\n\\taddress: %s"%(n,i["mac"]))
    if i["ip"]: print("\\tinet %s netmask 0xffffff00 broadcast 192.168.77.255"%i["ip"])
if me=="cat":
    # PPS objects: plain reads give nothing, cat gives the object
    for f in a: sys.stdout.write(open(f.replace("/pps/","/live/")).read())
    sys.exit(0)
if me=="usb":
    f=W+"/usb.txt"
    if os.path.exists(f): sys.stdout.write(open(f).read())
    sys.exit(0)
if me=="mount":
    s["log"].append(" ".join(a)); 
    if s["accept"]:
        n=0
        while "ecm%d"%n in s["ifs"]: n+=1
        s["ifs"]["ecm%d"%n]={"mac":"02:00:00:ba:bc:02","ip":None}
    save()
elif a==["-a"]: [show(n) for n in s["ifs"]]
elif a[0] not in s["ifs"]: sys.exit(1)
elif len(a)==1: show(a[0])
else:
    s["log"].append("ifconfig "+" ".join(a))
    if a[1]=="destroy": del s["ifs"][a[0]]
    else: s["ifs"][a[0]]["ip"]=a[1]
    save()
'''
class Car:
    def __init__(c,sh,modem=True,accept=True):
        c.w=tempfile.mkdtemp(); c.sh=sh; w=c.w; os.mkdir(w+"/bin"); os.mkdir(w+"/pps"); os.mkdir(w+"/live"); os.mkdir(w+"/h")
        for n in("ifconfig","mount","cat","usb"): open(w+"/bin/"+n,"w").write(FAKE); os.chmod(w+"/bin/"+n,0o755)
        s=open(os.environ.get("LINK_SH",P+"/babycam_link.sh")).read().replace("PATH=/proc/boot","PATH=%s/bin:/proc/boot"%w,1); open(w+"/h/babycam_link.sh","w").write(s); shutil.copy(P+"/babycam.env",w+"/h/")
        c.base={"mmx0":{"mac":"00:05:04:03:02:01","ip":"10.0.0.15"},"uap0":{"mac":"02:00:00:00:00:aa","ip":"10.0.1.1"}}
        c.m={"ecm0":{"mac":"02:00:00:00:00:00","ip":"10.0.2.2"},"ecm1":{"mac":"02:00:00:00:00:01","ip":"10.0.3.2"}}
        c.put({"ifs":dict(c.base,**(c.m if modem else {})),"log":[],"accept":accept})
        c.obj("usb-0.0.2","[n]@usb-0.0.2\nbusno::0x00\ndevno::0x02\nproduct_id::0x2530\nstackno::0\nvendor_id::0x0424\n")
        c.dio=subprocess.Popen(["sleep","100"]); c.start()
    def start(c):
        e=dict(os.environ,FAKE=c.w,BABYCAM_PPS=c.w+"/pps",BABYCAM_LOG=c.w+"/log",BABYCAM_OWNED=c.w+"/owned",BABYCAM_LINK_WAIT="0.2")
        c.p=subprocess.Popen([c.sh,c.w+"/h/babycam_link.sh",str(c.dio.pid)],env=e,stderr=open(c.w+"/err","a"))
    def put(c,s): json.dump(s,open(c.w+"/s.n","w")); os.rename(c.w+"/s.n",c.w+"/s")
    def s(c): return json.load(open(c.w+"/s"))
    def obj(c,n,t): open(c.w+"/live/"+n,"w").write(t); open(c.w+"/pps/"+n,"w").close()
    def plug(c,dev): c.obj("usb-0.0.%d"%dev,"[n]@usb\nbus::USB\nbusno::0x00\ndevno::0x%02x\nmanufacturer::babycam\nproduct::Babycam Dongle\nproduct_id::0x0104\nserial_number::bc0001\nstackno::0\nvendor_id::0x1d6b\n"%dev)
    def unplug(c,dev): os.remove(c.w+"/pps/usb-0.0.%d"%dev)
    def till(c,f,t=12):
        e=time.time()+t
        while time.time()<e:
            try:
                if f(c.s()): return True
            except ValueError: pass
            time.sleep(.1)
        return False
    def modem_ok(c): s=c.s(); return all(s["ifs"].get(n)==c.m[n] for n in c.m) and not any(l.startswith(("ifconfig ecm0","ifconfig ecm1")) for l in s["log"])
    def mounts(c): return [l for l in c.s()["log"] if "-Tio-pkt" in l]
    def end(c):
        c.dio.kill(); c.dio.wait()
        try: c.p.wait(6); r=True
        except subprocess.TimeoutExpired: c.p.kill(); r=False
        r=r and not open(c.w+"/err").read(); shutil.rmtree(c.w); return r
up=lambda s:any(n not in("ecm0","ecm1") and i["mac"].endswith("ba:bc:02") and i["ip"]=="192.168.77.3" for n,i in s["ifs"].items())
none=lambda s:not any(i["mac"].endswith("ba:bc:02") for i in s["ifs"].values())
def t_basic(sh):
    c=Car(sh); time.sleep(1.5); a=not c.mounts(); c.plug(3); b=c.till(up); time.sleep(1); m=c.mounts()
    d=m==["-Tio-pkt -opath=/dev/io-usb/io-usb,busnum=0,devnum=3 /lib/dll/devnp-ecm.so"]; e=c.modem_ok()
    return {"nothing done without the dongle":a,"link comes up":b,"driver started once, for the dongle only":d,"modem untouched":e,"ends with CarPlay, no shell errors":c.end()}
def t_replug(sh):
    c=Car(sh); c.plug(3); a=c.till(up); c.unplug(3); b=c.till(none); c.plug(10); d=c.till(up) and c.mounts()[-1].count("devnum=10")==1
    c.unplug(10); c.plug(11); f=c.till(lambda s:any("devnum=11" in l for l in s["log"]) and up(s)); r=c.modem_ok(); c.end()
    return {"unplug removes the link":a and b,"replug brings it back":d,"quick replug handled":f,"modem untouched by replugging":r}
def t_modem_late(sh):
    c=Car(sh,modem=False); c.plug(3); time.sleep(2); a=not c.mounts(); s=c.s(); s["ifs"].update(c.m); c.put(s); b=c.till(up) and c.modem_ok(); c.end()
    return {"waits for the modem to get its names first":a,"then comes up beside it":b}
def t_refused(sh):
    c=Car(sh,accept=False); c.plug(3); time.sleep(4); a=len(c.mounts())==2; b=c.modem_ok(); r=c.end(); return {"refusing driver: gives up after 2 tries":a and b and r}
def t_session(sh):
    c=Car(sh); c.plug(3); a=c.till(up); c.dio.kill(); c.dio.wait(); c.p.wait(6); c.dio=subprocess.Popen(["sleep","100"]); c.start(); time.sleep(2); b=len(c.mounts())==1 and up(c.s()); c.end(); return {"next CarPlay session reuses the link":a and b}
def t_other(sh):
    c=Car(sh); c.obj("usb-0.0.5","busno::0x00\ndevno::0x05\nproduct_id::0x0104\nserial_number::zz\nstackno::0\nvendor_id::0x1d6b\n"); time.sleep(2); a=not c.mounts(); c.end(); return {"other USB devices ignored":a}
def t_real(sh):
    import re
    R=os.path.dirname(P)+"/car-check-2026-12-28/run3/"
    if not os.path.exists(R+"pps.txt"): return {}      # needs logs from a real car, not published
    c=Car(sh); os.remove(c.w+"/pps/usb-0.0.2")
    for m in re.finditer(r"^##### \S*/(usb-\S+)\n(.*?)(?=^#####|\Z)",open(R+"pps.txt").read(),re.S|re.M): c.obj(m[1],m[2])
    a=c.till(up) and "devnum=3 " in c.mounts()[0]; c.end()
    c=Car(sh); os.remove(c.w+"/pps/usb-0.0.2"); t=open(R+"usb.txt").read().split("#####")[1]; open(c.w+"/usb.txt","w").write("#####"+t)
    b=c.till(up) and "busnum=0,devnum=3 " in c.mounts()[0]; time.sleep(1); b=b and len(c.mounts())==1; c.end()
    return {"finds the dongle in the car's own saved listing":a,"finds it with the usb tool if the listing is unreadable":b}
jobs=[(sh,t) for sh in(sys.argv[1:] or ["/bin/dash","/bin/ksh","/bin/bash"]) for t in(t_basic,t_replug,t_modem_late,t_refused,t_session,t_other,t_real)]
bad=0
with ThreadPoolExecutor(6) as x:
    for (sh,t),r in zip(jobs,x.map(lambda j:j[1](j[0]),jobs)):
        for k,v in r.items(): print("ok  " if v else "FAIL","[%s]"%sh,k); bad+=not v
sys.exit(bad>0)
