# ui-watch.sh <run script> <boots> <stop after this many failures>: boots of the run script; launchd (the boot's
# process 1) is watched from here without a debugger: should it end, how (its wait status, read from its zombie's
# /proc/<pid>/stat), the boot's last lines, and the boot is ended at once. A line per boot in /root/ui-watch.out.
H=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
mkdir -p /root/ui-watch; rm -f /root/ui-watch.out; f=0
for i in $(seq 1 $2); do
  old=" $(pgrep -x mldr | tr '\n' ' ') "
  bash "$H/boot-run.sh" $1 900 > /dev/null 2>&1 &
  B=$!
  # this boot's launchd: a new process 1 that is alive (not the last boot's, on its way out)
  L=""; for t in $(seq 1 1200); do for p in $(pgrep -x mldr); do case "$old" in *" $p "*) continue;; esac; grep -q "^NSpid:.*	1$" /proc/$p/status 2>/dev/null && grep -q "^State:	[RSD]" /proc/$p/status && L=$p; done; [ -n "$L" ] && break; sleep 0.05; done
  cp /proc/$L/maps /root/ui-watch/maps-$i.txt 2>/dev/null; echo "boot $i launchd $L $(date -u +%T)" >> /root/ui-watch/launchd-pids.txt
  died=""
  while kill -0 $B 2>/dev/null && ! grep -q RUN-DONE /tmp/agent-sim-run.out 2>/dev/null; do
    s=$(awk '{print $3}' /proc/$L/stat 2>/dev/null)
    if [ "$s" = Z ] || [ -z "$s" ]; then
      w=$(awk '{print $NF}' /proc/$L/stat 2>/dev/null)
      died="launchd ended at $(date -u +%T): wait status ${w:-?} (signal $(( ${w:-0} & 127 )), exit code $(( (${w:-0} >> 8) & 255 ))), $(pgrep -c mldr) mldr left"
      cp /root/.macos-prefix/private/var/log/com.apple.xpc.launchd/launchd.log /root/ui-watch/launchd-$i.log 2>/dev/null
      tail -c 200000 /root/.macos-prefix/private/var/log/dserver.log > /root/ui-watch/dserver-$i.log 2>/dev/null
      cp /tmp/applehost-last-words.log /root/ui-watch/last-words-$i.log 2>/dev/null
      for p in $(ps -eo pid,args | awk '/juicebox\/boo[t]\.sh/ {print $1}'); do kill -9 $p; done
      break
    fi
    sleep 2
  done
  wait $B
  line=$(grep "uitest:" /tmp/agent-sim-run.out | tail -1)
  echo "boot $i: ${line:-no answer}${died:+; $died} $(date -u +%T)" >> /root/ui-watch.out
  echo "$line" | grep -q passed || f=$((f+1))
  [ $f -ge $3 ] && break
done
echo WATCH-DONE >> /root/ui-watch.out
