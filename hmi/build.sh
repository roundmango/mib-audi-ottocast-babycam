#!/bin/zsh
# Patches the exact carplay_hook.jar that is installed in the car (release 2026-12-26) and tests it.
# Output: ../build/carplay_hook.jar
set -e
cd ${0:A:h}; P=${PWD:h}; mkdir -p ../build
REL=${BABYCAM_RELEASE:-$HOME/Downloads/install_2026-12-26_1750.zip}
IN=$(mktemp -d); trap 'rm -rf "$IN"' EXIT
unzip -p "$REL" mod/carplay/root/mnt/app/eso/hmi/lsd/jars/carplay_hook.jar > $IN/installed.jar
docker run --rm -v "$P":/p -v "$IN":/in eclipse-temurin:8-jdk bash -c '
  set -e
  V=/p/vendor/mib2q-carplay-rgi; STOCK=$V/java_stock/US_MU1316_lsd.jar
  ASM=$(ls $V/toolchain/java/asm*.jar | tr "\n" ":"); OSGI=$(ls $V/toolchain/java/org.osgi*.jar | tr "\n" ":")
  mkdir -p /w/car /w/tool /w/test; cd /p/hmi
  javac -nowarn -source 1.4 -target 1.4 -cp /in/installed.jar:$STOCK:$OSGI -d /w/car src/com/babycam/BabyCam.java 2>&1 | grep -v "^warning\|^[0-9]* warning" || true
  test -f /w/car/com/babycam/BabyCam.class
  javac -cp $ASM -d /w/tool BabyCamPatch.java
  java -cp /w/tool:$ASM BabyCamPatch /in/installed.jar $STOCK /w/car /in/out.jar
  javac -cp $ASM:/in/out.jar:$STOCK:$OSGI -d /w/test test/HookTest.java
  java -Xverify:all -cp /w/test:/in/out.jar:$STOCK:$OSGI:$ASM com.babycam.HookTest /in/installed.jar /in/out.jar
'
mv $IN/out.jar ../build/carplay_hook.jar
shasum -a 256 ../build/carplay_hook.jar
