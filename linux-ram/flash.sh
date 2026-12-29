#!/bin/bash
# flash.sh install : write flash-image.bin at 0x50000.   flash.sh restore : put the original contents of that same area back.
# Never touches 0x0-0x4FFFF (boot0, dtb package, env) or anything after the image. Needs loader mode. Can brick the dongle: read README.md first.
cd "$(dirname "$0")" || exit 1; FEL=${SUNXI_FEL:-sunxi-fel}; T=$(mktemp -d); die(){ echo "STOP: $*"; exit 1; }
# Two separate dumps of YOUR dongle's whole flash, which must be identical.
B=dongle-backup.bin; [ "$(stat -f%z $B 2>/dev/null)" = 16777216 ] && cmp $B dongle-backup-2.bin || die "need two identical 16 MB backups: $B and dongle-backup-2.bin"
python3 - "$1" $B $T <<'PY' || die "could not build the expected contents"
import sys
m,b,t=sys.argv[1:]; o=open(b,"rb").read(); i=open("flash-image.bin","rb").read(); s=0x50000
assert m in("install","restore") and len(o)==1<<24 and i[:8]==b"ANDROID!" and len(i)%4096==0 and s+len(i)<=0xF40000
p=i if m=="install" else o[s:0xa66000]   # the first, bigger image reached 0xa66000: always restore all of that
assert s+len(i)<=0xa66000
open(t+"/part","wb").write(p); print(m,"%#x-%#x"%(s,s+len(p)))
PY
[ "$2" = --dry-run ] && { echo "dry run: nothing written"; exit 0; }
timeout 8 $FEL version >/dev/null || die "not in loader mode"
timeout 100 $FEL spiflash-read 0 16777216 $T/pre >/dev/null || die "read before writing"
cmp -n 327680 $T/pre $B || die "start-up area differs from the backup"
caffeinate -is $FEL spiflash-write 0x50000 $T/part || echo "write reported an error; checking contents"
timeout 100 $FEL spiflash-read 0 16777216 $T/now >/dev/null || die "read back"
python3 - $T <<'PY' || die "FLASH DOES NOT MATCH: do not unplug, run again"
import sys
t=sys.argv[1]; a,n,p=(open(t+x,"rb").read() for x in("/pre","/now","/part")); s=0x50000; e=s+len(p)
r=(n[s:e]==p, n[:s]==a[:s], n[e:]==a[e:]); print("written area correct, start-up area untouched, rest untouched:",r); sys.exit(not all(r))
PY
echo "DONE AND VERIFIED"
