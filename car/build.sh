#!/bin/zsh
# Builds the two SD card folders: ../dist/install and ../dist/uninstall.
# Run overlay/build.sh and hmi/build.sh first.
set -e
cd ${0:A:h}; P=${PWD:h}
REL=${BABYCAM_RELEASE:-$HOME/Downloads/install_2026-12-26_1750.zip}
ROOT=mod/carplay/root/mnt/app
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT
mkdir -p $W/babycam/orig $W/babycam/new $W/babycam/prev; B=$W/babycam
unzip -p "$REL" $ROOT/root/hooks/carplay_monitor.sh > $B/orig/carplay_monitor.sh
unzip -p "$REL" $ROOT/eso/hmi/lsd/jars/carplay_hook.jar > $B/orig/carplay_hook.jar
cp card/babycam/setup.sh $B/
# Jars of versions that were installed in the car, so the card can update or undo them.
# Put jars of your own earlier builds in prev/N/ so that the card can update or undo them.
for j in $P/prev/*/carplay_hook.jar(N); do mkdir -p $B/prev/${j:h:t}; cp $j $B/prev/${j:h:t}/; done
cp $P/build/carplay_hook.jar $P/build/camera_overlay babycam_start.sh babycam_link.sh babycam.env $B/new/
python3 - $B/orig/carplay_monitor.sh $B/new/carplay_monitor.sh <<'PY'
import sys
s = open(sys.argv[1]).read()
at = "    cp_seed_renderer_pid_files\n    start_renderer altscreen_render initial\n"
assert s.count(at) == 1 and "babycam" not in s
line = '    [ -r "$H/babycam_start.sh" ] && /bin/sh "$H/babycam_start.sh" "$DIO_PID" </dev/null >/dev/null 2>&1 &\n'
open(sys.argv[2], "w").write(s.replace(at, line + at))
PY
docker run --rm --platform=linux/amd64 -v "$PWD":/s:ro -v "$B":/b qnx65-armv7-toolchain:15 \
    arm-unknown-nto-qnx6.5.0eabi-gcc -O2 -Wall /s/bc_same.c -o /b/bc_same
for a in install uninstall; do
    O=$P/dist/$a; rm -rf $O; mkdir -p $O/mod
    unzip -p "$REL" mod/command.sh > $O/mod/command.sh
    cat > $O/mod/custom.sh <<SH
#!/bin/sh
# M.I.B. -> Advanced Settings -> Run Custom Script. Baby camera: $a
case \$0 in */*) D=\${0%/*} ;; *) D=. ;; esac
D=\$(cd "\$D" && pwd) || exit 1
# GEM runs on MMX. Forward a launch on RCC (false once on MMX, so no loop).
if [ ! -d /mnt/app/eso/hmi/lsd ] && [ -d /net/mmx/mnt/app/eso/hmi/lsd ]; then
    exec on -f mmx /bin/sh "\$D/custom.sh"
fi
exec /bin/sh "\$D/babycam/setup.sh" $a
SH
    cp -R $B $O/mod/babycam
done
rm -rf $P/dist/uninstall/mod/babycam/new/{camera_overlay,babycam_start.sh,babycam_link.sh,babycam.env}
(cd $P/dist && find . -type f | sort | xargs shasum -a 256)
