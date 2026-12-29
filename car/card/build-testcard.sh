#!/bin/zsh
# dist/testcard/mod: install on the first run, save logs on later runs. Run car/build.sh and car/check/build.sh first.
set -e
P=${0:A:h:h:h}; O=$P/dist/testcard; rm -rf $O; mkdir -p $O; cp -R $P/dist/install/mod $O/mod
cp $P/car/card/testcard.sh $O/mod/custom.sh; cp $P/dist/check/mod/custom.sh $O/mod/logs.sh; cp $P/dist/check/mod/BABYCAM_CHECK $O/mod/
