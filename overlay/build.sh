#!/bin/zsh
# Host build (log sink, for tests) and QNX ARM build (OMX + Screen, for the car).
# Outputs: ../build/camera_overlay_host, ../build/camera_overlay
set -e
cd ${0:A:h}; mkdir -p ../build
echo "--- host ---"
clang -O1 -g -fsanitize=address,undefined -Wall -Wextra -Werror main.c sink_log.c cam_rect.c cam_edit.c -o ../build/camera_overlay_host
echo "--- QNX ARM ---"
docker run --rm --platform=linux/amd64 -v "${PWD:h}":/p qnx65-armv7-toolchain:15 bash -c '
  set -e
  cd /p/overlay
  CC=arm-unknown-nto-qnx6.5.0eabi-gcc
  ABI=/p/vendor/mib2q-carplay-rgi/toolchain/qnx65-abi/include
  SRCS="main.c sink_omx.c cam_present.c cam_rect.c cam_edit.c decoder/sink_omx_qnx.c"
  # The unit has these libraries, the toolchain does not: link against name-only stubs.
  stub(){ grep -hoE "$2" $SRCS | sort -u | sed "s/.*/int &(){return 0;}/" > /tmp/s.c; $CC -shared -fPIC -Wl,-soname,$1 /tmp/s.c -o /tmp/$1; }
  stub libscreen.so.1 "\bscreen_(create|destroy|get|set|manage|attach|flush)_[a-z_]+"
  stub libEGL.so.1    "\begl(BindAPI|ChooseConfig|CreateContext|CreateWindowSurface|DestroyContext|DestroySurface|GetDisplay|GetError|GetProcAddress|Initialize|MakeCurrent|SwapBuffers|SwapInterval|WaitNative)\b"
  stub libGLESv2.so.1 "\bgl[A-Z][A-Za-z0-9]+"
  stub libOmxCore.so  "\bOMX_(Deinit|FreeHandle|GetHandle|Init)\b"
  $CC -O2 -std=gnu99 -Wall -Wextra -Wno-unused-parameter -D__QNX__ -DPLATFORM_QNX -DBABYCAM_OMX \
      -fdata-sections -ffunction-sections -I$ABI -I$ABI/OMX $SRCS -o ../build/camera_overlay \
      -Wl,--gc-sections -Wl,--allow-shlib-undefined \
      -L/tmp -l:libscreen.so.1 -l:libOmxCore.so -l:libEGL.so.1 -l:libGLESv2.so.1 -lsocket -lm
  B=../build/camera_overlay
  R=arm-unknown-nto-qnx6.5.0eabi-readelf
  $R -h $B | grep Machine | grep -q ARM
  if arm-unknown-nto-qnx6.5.0eabi-nm $B | grep -qi emutls; then echo "emutls in binary"; exit 1; fi
  $R -d $B | grep NEEDED
  # every library symbol we need must be one the mod renderer already uses on the unit,
  # except those listed as new
  U="arm-unknown-nto-qnx6.5.0eabi-nm -D -u"
  $U $B | sed "s/.* //" | sort > /tmp/ours
  { $U /p/vendor/mib2q-carplay-rgi/build/altscreen_render; $U /p/vendor/mib2q-carplay-rgi/build/maneuver_render; } | sed "s/.* //" | sort -u > /tmp/known
  echo "imports not used by the mod renderers:"; comm -23 /tmp/ours /tmp/known | tr "\n" " "; echo
'
ls -l ../build/camera_overlay ../build/camera_overlay_host
