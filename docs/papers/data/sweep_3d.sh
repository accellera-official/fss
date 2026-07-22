#!/usr/bin/env bash
# sweep_3d.sh — cross-process language x transport federation sweep.
#
# Emits one CSV row per cell to stdout:
#   hop1,hop2,init,ctrl,dev,frames,ns_per_txn,txns_per_sec,rx,ok
#
# Enabled by the 2026-07-21 measurability fixes: rate is taken AT THE SINK
# (steady-state, teardown excluded), zenoh no longer drops frames, and runs
# terminate cleanly instead of hanging.  N is held MODEST (inside every
# transport's delivery cap and below the rust-controller runaway) because the
# at-sink bracket needs no teardown amortisation.
#
# Usage: sweep_3d.sh <build_dir> <frames> > out.csv
set -u
BUILD="${1:?build dir}"; FRAMES="${2:-200}"
H="$BUILD/examples/fss-artefacts"
HOST="$BUILD/examples/platforms/can_bus/fss_can_platform_host"
INPROC="inproc:$BUILD/transports/libfss_inproc.so"
SHM="shm:$BUILD/transports/libfss_shm.so"
ZENOH="zenoh:$BUILD/transports/libfss_zenoh.so"

so() { # role(initiator|controller|target) lang -> .so path
  local r=$1 l=$2 mid=paced
  [ "$r" = controller ] && mid=queued
  ls $H/fss_can_${r}_${mid}_${l}/*${l}.* 2>/dev/null | head -1
}

# hop-dependent watchdog: inproc is ~1s; shm a few s; zenoh has settle delays.
tmo_for() { case "$1 $2" in *zenoh*) echo 60;; *shm*) echo 40;; *) echo 25;; esac; }

# name -> plugin spec
plug() { case "$1" in inproc) echo "$INPROC";; shm) echo "$SHM";; zenoh) echo "$ZENOH";; esac; }

LANGS="systemc rust fmi python"
KINDS="inproc shm zenoh"
echo "hop1,hop2,init,ctrl,dev,frames,ns_per_txn,txns_per_sec,rx,ok"
# FULL 576: 9 hop pairs (hop1 x hop2) x 64 language triples.
for k1 in $KINDS; do for k2 in $KINDS; do
  h1=$(plug $k1); h2=$(plug $k2)
  for in in $LANGS; do for ct in $LANGS; do for dv in $LANGS; do
    tmo=$(tmo_for "$k1" "$k2")
    perl -e 'setpgrp(0,0); exec @ARGV' \
      "$HOST" --hop1 "$h1" --hop2 "$h2" \
      --initiator "$(so initiator $in)" \
      --controller "$(so controller $ct)" \
      --device "$(so target $dv)" \
      --frames "$FRAMES" >/tmp/fss_sweep_cell.out 2>&1 &
    p=$!; w=0
    while kill -0 $p 2>/dev/null; do sleep 1; w=$((w+1)); if [ $w -ge $tmo ]; then kill -KILL -$p 2>/dev/null; break; fi; done
    wait $p 2>/dev/null
    ns=$(grep -oE 'ns_per_txn=[0-9.]+' /tmp/fss_sweep_cell.out | head -1 | cut -d= -f2)
    tp=$(grep -oE 'txns_per_sec=[0-9.]+' /tmp/fss_sweep_cell.out | head -1 | cut -d= -f2)
    rx=$(grep -oE 'acked=[0-9]+/[0-9]+' /tmp/fss_sweep_cell.out | head -1 | cut -d= -f2 | cut -d/ -f1)
    [ -z "$rx" ] && rx=$(grep -oE 'count=[0-9]+/[0-9]+|rx=[0-9]+' /tmp/fss_sweep_cell.out | head -1 | grep -oE '[0-9]+' | head -1)
    ok=0; grep -q "PLATFORM CAN PASS: acked=$FRAMES/$FRAMES" /tmp/fss_sweep_cell.out && ok=1
    echo "$k1,$k2,$in,$ct,$dv,$FRAMES,${ns:-NA},${tp:-NA},${rx:-0},$ok"
  done; done; done
done; done
