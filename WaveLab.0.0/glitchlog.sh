#!/bin/bash
# Low-overhead 1 Hz recorder. Run it, play until the crackle happens a couple
# of times, Ctrl-C, then hand the log back for analysis.
#
#   ./glitchlog.sh            -> writes /tmp/glitch.csv
#   ./glitchlog.sh mylog.csv
OUT=${1:-/tmp/glitch.csv}
HZ=$(getconf CLK_TCK)
RP=$(pgrep -x reaper | head -1)
JP=$(pgrep -x jackd  | head -1)
XP=$(pgrep -x Xorg   | head -1)
echo "recording to $OUT   (reaper=$RP jackd=$JP Xorg=$XP)"
echo "play until you hear the crackle at least twice, then Ctrl-C"
{
echo "t,reaper_gui,reaper_afx,jackd,xorg,othermax,othername,freq_mhz,pkg_c,ctxt_per_s,irq_per_s,runq"
declare -A pv; pctx=0; pirq=0; t0=$(date +%s)
cpu_of(){ local p=$1 s u k; [ -z "$p" ] && { echo 0; return; }
  s=$(sed 's/(.*)/X/' /proc/$p/stat 2>/dev/null) || { echo 0; return; }
  u=$(cut -d' ' -f14 <<<"$s"); k=$(cut -d' ' -f15 <<<"$s"); echo $((u+k)); }
while true; do
  now=$(date +%s); el=$((now-t0))
  # reaper: split gui (biggest non-mediaafx) vs sum of mediaafx
  rg=0; ra=0
  if [ -n "$RP" ]; then
    for t in /proc/$RP/task/*; do
      tid=${t##*/}; c=$(cat $t/comm 2>/dev/null)
      s=$(sed 's/(.*)/X/' $t/stat 2>/dev/null) || continue
      v=$(( $(cut -d' ' -f14 <<<"$s") + $(cut -d' ' -f15 <<<"$s") ))
      k="r$tid"; d=$(( v - ${pv[$k]:-$v} )); pv[$k]=$v
      case "$c" in *mediaafx*) ra=$((ra+d));; *) [ $d -gt $rg ] && rg=$d;; esac
    done
  fi
  for nm in J X; do :; done
  jv=$(cpu_of $JP); k=jj; jd=$(( jv - ${pv[$k]:-$jv} )); pv[$k]=$jv
  xv=$(cpu_of $XP); k=xx; xd=$(( xv - ${pv[$k]:-$xv} )); pv[$k]=$xv
  # biggest other process this second
  om=0; on="-"
  for p in $(ps -eo pid --no-headers); do
    [ "$p" = "$RP" ] || [ "$p" = "$JP" ] || [ "$p" = "$XP" ] || {
      v=$(cpu_of $p); [ "$v" = "0" ] && continue
      k="o$p"; d=$(( v - ${pv[$k]:-$v} )); pv[$k]=$v
      [ $d -gt $om ] && { om=$d; on=$(cat /proc/$p/comm 2>/dev/null); }; }
  done
  f=$(awk '/MHz/{s+=$4;n++}END{if(n)printf "%.0f",s/n}' /proc/cpuinfo)
  pk=$(( $(cat /sys/class/thermal/thermal_zone1/temp 2>/dev/null || echo 0)/1000 ))
  ctx=$(awk '/^ctxt/{print $2}' /proc/stat); irq=$(awk '/^intr/{print $2}' /proc/stat)
  dctx=$((ctx-pctx)); dirq=$((irq-pirq)); pctx=$ctx; pirq=$irq
  rq=$(cut -d/ -f1 /proc/loadavg | tr -d ' ' )
  rq=$(awk '{print $4}' /proc/loadavg)
  printf "%d,%d,%d,%d,%d,%d,%s,%s,%d,%d,%d,%s\n" \
    $el $((rg*100/HZ)) $((ra*100/HZ)) $((jd*100/HZ)) $((xd*100/HZ)) \
    $((om*100/HZ)) "$on" "$f" $pk $dctx $dirq "$rq"
  sleep 1
done
} | tee "$OUT"
