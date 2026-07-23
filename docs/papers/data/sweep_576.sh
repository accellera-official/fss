#!/usr/bin/env bash
# sweep_576.sh — full 576 language x transport federation THROUGHPUT sweep, driven
# by the current orchestrator path (fss_can_matrix_host + fss_orchestrate + the
# generic agent-c), i.e. the real cross-PROCESS standard deliverable.
#
# This replaces the earlier sweep_3d.sh, which drove the hand-wired platform_host
# oracle removed in the cleanup (f95f76c).  Models are now selected BY NAME against
# one --model-dir (the model-by-name discipline), never by artefact .so path.
#
# Emits one CSV row per cell to stdout (same schema plot_576_surface.py consumes):
#   hop1,hop2,init,ctrl,dev,frames,ns_per_txn,txns_per_sec,rx,ok
#
# The engine reports at-sink, steady-state rate (teardown excluded) on its own
# PASS/PERF lines (engine.c):
#   PLATFORM CAN PASS: acked=F/F
#   PLATFORM CAN PERF: frames=F ns_per_txn=N txns_per_sec=T
#
# Usage: sweep_576.sh <build_dir> <frames> > sweep_576.csv
set -u
BUILD="${1:?build dir}"; FRAMES="${2:-200}"

HOST="$BUILD/reference/examples/platforms/can_bus/fss_can_matrix_host"
MODEL_DIR="$BUILD/reference/examples/platforms/can_bus/models"
AGENT_C="$BUILD/reference/runtime/agents/agent_c/fss-agent-c"
T_INPROC="$BUILD/transports/libfss_inproc.so"
T_SHM="$BUILD/transports/libfss_shm.so"
T_ZENOH="$BUILD/transports/libfss_zenoh.so"

for f in "$HOST" "$AGENT_C" "$T_INPROC" "$T_SHM" "$T_ZENOH"; do
  [ -e "$f" ] || { echo "missing: $f" >&2; exit 2; }
done

# role(initiator|controller|target) lang -> model NAME (matches CMake _reg names).
mname() {
  local role=$1 lang=$2
  case "$role" in
    initiator)  echo "fss_can_initiator_paced_${lang}";;
    controller) echo "fss_can_controller_queued_${lang}";;
    target)     echo "fss_can_target_paced_${lang}";;
  esac
}
plug() { case "$1" in inproc) echo "$T_INPROC";; shm) echo "$T_SHM";; zenoh) echo "$T_ZENOH";; esac; }
# hop-dependent watchdog: cross-process, 200 frames — be generous so a slow but
# WORKING cell is never false-killed (a real hang is the known §3 deadlock).
tmo_for() { case "$1 $2" in *zenoh*) echo 90;; *shm*) echo 60;; *) echo 30;; esac; }

LANGS="systemc rust fmi python"
KINDS="inproc shm zenoh"
echo "hop1,hop2,init,ctrl,dev,frames,ns_per_txn,txns_per_sec,rx,ok"
for k1 in $KINDS; do for k2 in $KINDS; do
  h1=$(plug "$k1"); h2=$(plug "$k2")
  for in in $LANGS; do for ct in $LANGS; do for dv in $LANGS; do
    tmo=$(tmo_for "$k1" "$k2")
    # own process group so the watchdog kills the WHOLE federation (agents too).
    perl -e 'setpgrp(0,0); exec @ARGV' \
      "$HOST" \
      --inproc "$T_INPROC" --shm "$T_SHM" --agent-c "$AGENT_C" \
      --hop1 "$k1:$h1" --hop2 "$k2:$h2" \
      --model-dir "$MODEL_DIR" \
      --initiator  "$(mname initiator  "$in")" \
      --controller "$(mname controller "$ct")" \
      --device     "$(mname target     "$dv")" \
      --frames "$FRAMES" >/tmp/fss_sweep_cell.out 2>&1 &
    p=$!; w=0
    while kill -0 $p 2>/dev/null; do sleep 1; w=$((w+1)); if [ $w -ge $tmo ]; then kill -KILL -$p 2>/dev/null; break; fi; done
    wait $p 2>/dev/null
    ns=$(grep -oE 'ns_per_txn=[0-9.]+' /tmp/fss_sweep_cell.out | head -1 | cut -d= -f2)
    tp=$(grep -oE 'txns_per_sec=[0-9.]+' /tmp/fss_sweep_cell.out | head -1 | cut -d= -f2)
    rx=$(grep -oE 'acked=[0-9]+/[0-9]+' /tmp/fss_sweep_cell.out | head -1 | cut -d= -f2 | cut -d/ -f1)
    ok=0; grep -q "PLATFORM CAN PASS: acked=$FRAMES/$FRAMES" /tmp/fss_sweep_cell.out && ok=1
    echo "$k1,$k2,$in,$ct,$dv,$FRAMES,${ns:-NA},${tp:-NA},${rx:-0},$ok"
  done; done; done
done; done
