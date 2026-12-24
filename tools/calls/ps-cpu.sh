#!/bin/bash
# In macOS: what `ps -o %cpu` says of a program that spins (well over 50) and of one that has gone to sleep (about 0).
# A guard on an app's CPU use is worth nothing where these are always 0 (docs/burndown.md, S43). Exits with 1 when wrong,
# as it does on a Linux whose kernel tells no thread's load (/proc/<pid>/task/<tid>/sched missing: before 6.15,
# CONFIG_SCHED_DEBUG off).
# (spins for 4 s, then sleeps)
/usr/bin/perl -e 'my $t = time + 4; 1 while time < $t; sleep 20' &
p=$!
trap 'kill $p 2> /dev/null' EXIT
sleep 2.5; busy=$(ps -o %cpu= -p $p | tr -d ' ')
sleep 5; rested=$(ps -o %cpu= -p $p | tr -d ' ')
if [ -n "$busy" ] && [ -n "$rested" ] && awk -v b="$busy" -v r="$rested" 'BEGIN { exit !(b > 60 && r < 5) }'; then
	echo "ps-cpu: spinning $busy%, then asleep $rested%: right"
else
	echo "ps-cpu: spinning $busy%, then asleep $rested%: WRONG"; exit 1
fi
