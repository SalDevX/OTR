#!/bin/bash
# Samples per-thread CPU for the audio stack every 0.5 s and prints a line
# whenever the total jumps. Run it, play until the crackle happens, then look
# at which thread rose. Ctrl-C to stop.
#
#   ./spikewatch.sh            watch reaper + jackd + Xorg
#   ./spikewatch.sh 20         also print a heartbeat every 20 samples
HEART=${1:-0}
declare -A prev
tick=0
hz=$(getconf CLK_TCK)
echo "sampling every 0.5 s; a line prints when a thread moves more than 3% of a core"
echo "time     process/thread            %core   note"
while true; do
  now=$(date +%s.%N); line=""
  for p in $(pgrep -x 'reaper|jackd|Xorg|pipewire|wineserver' 2>/dev/null); do
    pn=$(cat /proc/$p/comm 2>/dev/null) || continue
    for t in /proc/$p/task/*; do
      tid=${t##*/}
      read -r _ tcomm _ rest < <(sed 's/(\(.*\))/\1/' $t/stat 2>/dev/null) || continue
      set -- $(cut -d' ' -f14,15 <<<"$(sed 's/(.*)/X/' $t/stat 2>/dev/null)")
      ut=$1; st=$2; [ -z "$ut" ] && continue
      tot=$((ut+st))
      key="$p:$tid"
      if [ -n "${prev[$key]}" ]; then
        d=$((tot-${prev[$key]}))
        pct=$(awk -v d=$d -v hz=$hz 'BEGIN{printf "%.1f",100*d/hz/0.5}')
        big=$(awk -v x=$pct 'BEGIN{print (x>3.0)?1:0}')
        [ "$big" = "1" ] && line="$line\n  $(date +%H:%M:%S)  $pn/$tcomm($tid)  ${pct}%"
      fi
      prev[$key]=$tot
    done
  done
  [ -n "$line" ] && echo -e "${line:2}"
  tick=$((tick+1))
  [ "$HEART" != "0" ] && [ $((tick % HEART)) -eq 0 ] && echo "  $(date +%H:%M:%S)  -- alive --"
  sleep 0.5
done
