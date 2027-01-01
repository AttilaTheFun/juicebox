#!/bin/bash
# In macOS: whose quarantine flag holds a program back: its outermost bundle's, however it is started. quarantine-bundle.mac.txt is its
# output on macOS 27.0.1 (there with one start after another). Run by quarantine.sh.
W=$(mktemp -d /private/tmp/quarantine-bundle.XXXXXX); cd "$W" || exit 1; trap 'cd /; rm -rf "$W"' EXIT
printf '#include <stdio.h>\nint main(void) { puts("ran"); return 0; }\n' > p.c && xcrun clang -o p p.c || exit 100
F='0083;65000000;Safari;'; approved='00c3;65000000;Safari;'; sandboxed='0086;65000000;Safari;'; n=0
fresh() { n=$((n+1)); D="$W/$n"; mkdir "$D"; }
make() { mkdir -p "$1/Contents/MacOS"; cp p "$1/Contents/MacOS/app"; printf '<plist version="1.0"><dict><key>CFBundleExecutable</key><string>app</string><key>CFBundleIdentifier</key><string>dev.juicebox.hold.%s</string><key>CFBundlePackageType</key><string>APPL</string></dict></plist>' "$n${2:-}" > "$1/Contents/Info.plist"; codesign -f -s - "$1" 2> /dev/null; }
q() { xattr -w com.apple.quarantine "${2:-$F}" "$1"; }
app() { fresh; make "$D/$1"; }
bare() { fresh; mkdir -p "$D/$1"; cp p "$D/$1/app"; }
deep() { fresh; mkdir -p "$D/$1/Contents/MacOS"; cp p "$D/$1/Contents/MacOS/app"; }
nest() { fresh; make "$D/In.app" in; make "$D/Out.app" out; mkdir "$D/Out.app/Contents/Helpers"; mv "$D/In.app" "$D/Out.app/Contents/Helpers/"; codesign -f -s - "$D/Out.app" 2> /dev/null; }
in_out() { fresh; make "$D/In.app"; mkdir -p "$D/$1"; mv "$D/In.app" "$D/$1/"; }
# <what it is> <program>, from the folder it is called in: all of them side by side, each given 15 seconds to end
start() { t=$((${t:-100}+1)); start_one "$@" > "$W/said.$t" 2>/dev/null & }
start_one() { "$2" > "$W/out.$t" 2>&1 & local p=$!; for _ in $(seq 60); do kill -0 $p 2> /dev/null || break; sleep 0.25; done
	if kill -0 $p 2> /dev/null; then echo "$1: waits"; kill -9 $p; return; fi
	wait $p; local r=$?; if [ $r = 0 ] && [ "$(cat "$W/out.$t")" = ran ]; then echo "$1: runs"; elif [ $r = 126 ]; then echo "$1: refused (126)"; else echo "$1: status $r"; fi; }

for flag in none folder program both; do for by in full relative inside link linked-folder link-inside; do
	app A.app; A="$D/A.app"
	case $flag in folder|both) q "$A" ;; esac
	case $flag in program|both) q "$A/Contents/MacOS/app" ;; esac
	case $by in
	full) start "$flag flagged, by its full path" "$A/Contents/MacOS/app" ;;
	relative) cd "$D"; start "$flag flagged, by a path from beside the app" ./A.app/Contents/MacOS/app; cd "$W" ;;
	inside) cd "$A/Contents/MacOS"; start "$flag flagged, by ./app inside it" ./app; cd "$W" ;;
	link) ln -s "$A/Contents/MacOS/app" "$D/other"; start "$flag flagged, by a link outside the app" "$D/other" ;;
	linked-folder) ln -s "$A" "$D/Other"; start "$flag flagged, through a link to the app" "$D/Other/Contents/MacOS/app" ;;
	link-inside) ln "$A/Contents/MacOS/app" "$D/second"; start "$flag flagged, by a second name outside the app" "$D/second" ;;
	esac
done; done
nest; q "$D/Out.app"; start "an app in a flagged app, by its full path" "$D/Out.app/Contents/Helpers/In.app/Contents/MacOS/app"
mkdir "$D/Out.app/Contents/Tools"; cp p "$D/Out.app/Contents/Tools/tool"; start "a tool in a flagged app" "$D/Out.app/Contents/Tools/tool"
deep B.bundle; q "$D/B.bundle"; start "a program in a flagged .bundle" "$D/B.bundle/Contents/MacOS/app"
nest; q "$D/Out.app/Contents/Helpers/In.app"; start "only the inner app flagged, the inner's program" "$D/Out.app/Contents/Helpers/In.app/Contents/MacOS/app"
start "only the inner app flagged, the outer's program" "$D/Out.app/Contents/MacOS/app"
nest; q "$D/Out.app/Contents/Helpers/In.app/Contents/MacOS/app"; start "only the inner's program flagged, that" "$D/Out.app/Contents/Helpers/In.app/Contents/MacOS/app"
bare plain; q "$D/plain"; start "a program in a flagged plain folder" "$D/plain/app"
deep A.app; q "$D/A.app"; start "a flagged .app without Info.plist" "$D/A.app/Contents/MacOS/app"
deep A.app; q "$D/A.app/Contents/MacOS/app"; start "a flagged program in a .app without Info.plist" "$D/A.app/Contents/MacOS/app"
bare A.app; q "$D/A.app"; start "a program right in a flagged .app folder without Contents" "$D/A.app/app"
app A; q "$D/A"; start "an app whose folder has no ending, flagged" "$D/A/Contents/MacOS/app"
app A; q "$D/A/Contents/MacOS/app"; start "an app whose folder has no ending, its program flagged" "$D/A/Contents/MacOS/app"
for e in framework xpc appex plugin kext txt; do app "A.$e"; q "$D/A.$e"; start "a flagged .$e" "$D/A.$e/Contents/MacOS/app"; done
app A.app; mkdir "$D/A.app/Contents/Tools"; cp p "$D/A.app/Contents/Tools/tool"; q "$D/A.app/Contents/Tools/tool"; start "a flagged tool in an app that isn't" "$D/A.app/Contents/Tools/tool"
app A.app; cp p "$D/A.app/tool"; q "$D/A.app"; start "a tool beside Contents in a flagged app" "$D/A.app/tool"
app A.app; q "$D/A.app" "$approved"; q "$D/A.app/Contents/MacOS/app"; start "an approved app, its program flagged" "$D/A.app/Contents/MacOS/app"
app A.app; q "$D/A.app"; q "$D/A.app/Contents/MacOS/app" "$approved"; start "a flagged app, its program approved" "$D/A.app/Contents/MacOS/app"
app A.app; q "$D/A.app/Contents/MacOS/app" "$sandboxed"; start "an app that isn't, its program written by a sandboxed one (0086)" "$D/A.app/Contents/MacOS/app"
app A.app; q "$D/A.app" "$sandboxed"; start "an app written by a sandboxed one (0086 on the folder only)" "$D/A.app/Contents/MacOS/app"
for e in A.txt A.xyz A.bundle A.framework A.d A.1; do bare $e; q "$D/$e"; start "a program right in a flagged $e" "$D/$e/app"; done
for e in A.xyz A; do deep $e; q "$D/$e"; start "in Contents/MacOS of a flagged $e, no Info.plist" "$D/$e/Contents/MacOS/app"; done
bare A.xyz; echo '<plist version="1.0"><dict><key>CFBundleExecutable</key><string>app</string><key>CFBundleIdentifier</key><string>dev.juicebox.shallow</string></dict></plist>' > "$D/A.xyz/Info.plist"; q "$D/A.xyz"; start "in a flagged A.xyz with an Info.plist beside it" "$D/A.xyz/app"
for e in Out.app Out.app/Contents Out.xyz Out.xyz/Contents Out.framework Out/Contents; do in_out $e; q "$D/$e/In.app"; start "a flagged app in $e that isn't" "$D/$e/In.app/Contents/MacOS/app"; done
app A.app; q "$D/A.app/Contents"; start "only the app's Contents folder flagged" "$D/A.app/Contents/MacOS/app"
bare A.app; q "$D/A.app/app"; start "a flagged program right in a .app that isn't" "$D/A.app/app"
for e in A.APP A.App .app; do bare $e; q "$D/$e"; start "a program right in a flagged $e" "$D/$e/app"; done
for e in A.app.old .APP; do deep $e; q "$D/$e"; start "in Contents/MacOS of a flagged $e, no Info.plist" "$D/$e/Contents/MacOS/app"; done
versions() { fresh; F_="$D/$1"; mkdir -p "$F_/Versions/A/Resources"; cp p "$F_/Versions/A/app"; echo '<plist version="1.0"><dict><key>CFBundleIdentifier</key><string>dev.juicebox.versions</string></dict></plist>' > "$F_/Versions/A/Resources/Info.plist"; }
for e in A.framework A.old A; do versions $e; ln -s A "$F_/Versions/Current"; q "$F_"; start "in Versions/A of a flagged $e, with Versions/Current and its Info.plist" "$F_/Versions/A/app"; done
versions A.framework; q "$F_"; start "the same without Versions/Current" "$F_/Versions/A/app"
versions A.framework; ln -s Versions/A/Resources "$F_/Resources"; q "$F_"; start "the same with a link to its Resources instead" "$F_/Versions/A/app"
versions A.framework; ln -s A "$F_/Versions/Current"; rm "$F_/Versions/A/Resources/Info.plist"; q "$F_"; start "the same with Versions/Current and no Info.plist" "$F_/Versions/A/app"
wait; cat "$W"/said.*
