#!/bin/zsh
# Builds dist/check (card folder) and dist/babycam-check-only.zip
set -e
P=${0:A:h:h:h}; O=$P/dist/check; REL=${BABYCAM_RELEASE:-$HOME/Downloads/install_2026-12-26_1750.zip}
rm -rf $O; mkdir -p $O/mod; cp $P/car/check/custom.sh $O/mod/
unzip -p "$REL" mod/command.sh > $O/mod/command.sh
echo "Baby camera check-only card" > $O/mod/BABYCAM_CHECK
rm -f $P/dist/babycam-check-only.zip; (cd $O && zip -qrX $P/dist/babycam-check-only.zip mod); ls -la $O/mod
