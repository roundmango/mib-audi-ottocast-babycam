"""Build the Android boot image boot0 loads from 0x50000: our zImage + appended dtb. Writes flash-image.bin. Does not touch the dongle."""
import struct,hashlib,os
D=os.path.dirname(os.path.abspath(__file__))+"/"; z=open(D+"zImage-babycam","rb").read()
s,e=struct.unpack_from("<II",z,0x28); z=z[s:e]                                # drop the upload padding: the dtb must follow directly
d=open(D+"babycam.dtb","rb").read(); assert d[:4]==b"\xd0\x0d\xfe\xed"; d=d[:struct.unpack_from(">I",d,4)[0]]
k=z+d; k+=b"\0"*(-len(k)%4); stock=open(D+"dongle-backup.bin","rb").read(); h=bytearray(stock[0x50000:0x50800])
struct.pack_into("<4I",h,8,len(k),0x40008000,0,0x41000000)                     # no ramdisk; everything else as in the stock header
sh=hashlib.sha1()
for x in(k,b"",b""): sh.update(x); sh.update(struct.pack("<I",len(x)))
h[576:608]=sh.digest()+b"\0"*12; o=bytes(h)+k; o+=b"\xff"*(-len(o)%4096); end=0x50000+len(o)
assert end<=0xF40000,"runs into the settings area"
assert 0x40008000+len(k)<0x41008000,"would overwrite boot0's env buffer"
assert 0x40007800+len(o)+0x2000<0x40800000,"too big: %d bytes, would overwrite boot0's heap at 0x40800000 while loading"%len(o)
open(D+"flash-image.bin","wb").write(o); print("kernel+dtb",len(k),"image",len(o),"flash 0x50000-%#x"%end,"zImage magic",hex(struct.unpack_from("<I",o,0x800+0x24)[0]),"dtb at",hex(len(z)))
