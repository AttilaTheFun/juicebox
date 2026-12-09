# age-loop.sh <cycles>: the workload the lease had when the UI test was failing (simulator screens, a Visor build with
# no cache, then the UI test with the catcher), over and over; after each UI test a line with what a long-lived lease
# may pile up. Stops early when the disk has less than 3 GB.
H=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd); rm -f /root/age.out
for c in $(seq 1 $1); do
  bash $H/boot-run.sh $H/runs/screens.sh 1000 > /dev/null 2>&1
  bash $H/boot-run.sh $H/runs/visor-build.sh 1700 > /dev/null 2>&1; b=$(tail -1 /root/shots/build.txt 2>/dev/null)
  bash $H/boot-run.sh $H/runs/uitest-catch.sh 900 > /dev/null 2>&1; u=$(grep "uitest:" /tmp/agent-sim-run.out | tail -1)
  free=$(df -BG --output=avail /root | tail -1 | tr -d ' G')
  echo "cycle $c $(date -u +%T): ${u:-ui no answer}; build: ${b:-none}; disk free ${free}G; iokitd.err $(( $(stat -c %s /tmp/iokitd.err 2>/dev/null || echo 0) / 1048576 ))M; MemAvailable $(awk '/MemAvailable/ {print int($2/1024)}' /proc/meminfo)M; slab $(awk '/^Slab/ {print int($2/1024)}' /proc/meminfo)M; processes $(ls -d /proc/[0-9]* | wc -l); load $(cut -d' ' -f1-3 /proc/loadavg)" >> /root/age.out
  [ "${free:-0}" -lt 3 ] && { echo "stopped: disk" >> /root/age.out; break; }
done
echo AGE-DONE >> /root/age.out
