#!/bin/bash
# Disk images line by line as on a Mac (disk-images.mac.txt is this script's output on macOS 27.0.1). The images are made here, of files
# of its own. In macOS, in a desktop session:
#   juicebox-ci run --timeout 240 -- tools/calls/disk-images.sh             compares, and exits with 0 when every line is the Mac's
#   tools/calls/disk-images.sh --print                                      prints its lines instead
here=$(cd "$(dirname "$0")" && pwd); parts=${PARTS:-apple guid none options wrong flagged ends looked}
# (what differs from one run to the next: the folder, numbers of disks and processes, dates, and hdiutil's advice to use another command; and a
# link's mode, which Linux doesn't keep)
C() { local said status; said=$("$@" 2>&1); status=$?; echo "\$ $*"; echo "$said"; [ $status = 0 ] || echo "  status $status"; }
tidy() { grep -v "is deprecated. Please use\|^$" | sed -E "s#(/private)?$W#…#g; s#disk[0-9]+#diskN#g; s#(process ID +: ).*#\1N#; s#mounted by $(id -un)#mounted by me#; s#(mounting user +: )$(id -un)#\1me#; s#[A-Z][a-z][a-z] +[0-9]+ [0-9]+:[0-9]+ #DATE #; s#[$][0-9A-F]{8}#SUM#g; s#^l[rwx-]{9}@? +#l… #; s#any/dmg\.[A-Za-z0-9]+#any/dmg.X#; s#^(/dev/disk[^ 	]*) +	#\1 	#"; }
# (what hdiutil says of one image. The parts run side by side, and it complains when it meets another's disk that is just going away: asked again)
said() { local to; to=$(mktemp "$W/said.XXXXXX"); for i in $(seq 20); do hdiutil info > "$to" 2> "$to.error"; [ -s "$to.error" ] || break; sleep 0.3; done; cat "$to.error" >&2; cat "$to"; }
info() { said | awk -v image="$1" '/^====/ { if (mine) printf "%s", block; block = ""; mine = 0; next } { block = block $0 "\n" } /^image-path/ && index($0, image) { mine = 1 } END { if (mine) printf "%s", block }' | sort | grep -v "^image-alias\|^driver\|^framework  "; }
# (the lines of one image's disks)
nodes() { ls -ln $(info "$1" | awk '/^\/dev/ { print $1; sub("/dev/", "/dev/r"); print $1 }') | awk '{ print $1, $3, $4, $NF }'; }

make() { # <part> [none | guid]: a volume "Jb <part>", its image $1.dmg
	mkdir -p "$1/Folder/Empty" "$1/App.app/Contents/MacOS"; echo hello > "$1/file"; seq 100000 > "$1/Folder/long"; ln -s ../file "$1/Folder/link"; printf '#!/bin/sh\necho "$0 runs"\n' > "$1/tool"; chmod 755 "$1/tool"; chmod 600 "$1/Folder/long"
	cp "$W/program" "$1/App.app/Contents/MacOS/App"; printf '<plist version="1.0"><dict><key>CFBundleExecutable</key><string>App</string><key>CFBundleIdentifier</key><string>dev.juicebox.image</string></dict></plist>\n' > "$1/App.app/Contents/Info.plist"; codesign -s - "$1/App.app" 2> /dev/null
	hdiutil makehybrid -quiet -hfs -hfs-volume-name "Jb $1" -o "$1.raw.dmg" "$1" || echo "makehybrid: status $?"
	[ -z "$2" ] || { "$W/map" "$1.raw.dmg" "$1.map.dmg" "$2" && mv "$1.map.dmg" "$1.raw.dmg"; }
	hdiutil convert -quiet -format UDZO -o "$1.dmg" "$1.raw.dmg" || echo "convert: status $?"
}
whole() { # <part> <map>: everything about one image
	make "$1" "$2"; V="/Volumes/Jb $1"
	C hdiutil attach -noverify "$W/$1.dmg"; C ls -ln "$V"; C ls -lan "$V/Folder"; mount | grep "Jb $1"; C diff -r "$1" "$V"; C cat "$V/file"; C "$V/tool"; C "$V/App.app/Contents/MacOS/App"; C codesign --verify --strict "$V/App.app"
	C touch "$V/new"; C rm "$V/file"; C test -w "$V"; info "$W/$1.dmg"; nodes "$W/$1.dmg"; C diskutil list "$(mount | sed -nE "s#^(/dev/disk[0-9]+).* on $V .*#\1#p")"; C hdiutil attach "$W/$1.dmg"
	(cd "$V" && exec sleep 20) & busy=$!; sleep 1; C hdiutil detach "$V"; C umount "$V"; kill $busy; wait $busy 2> /dev/null; C hdiutil detach "$V"; C ls "$V"; C hdiutil detach "$V"; info "$W/$1.dmg"
}
apple() { whole apple; }
guid() { whole guid guid; }
none() { whole none none; }
options() {
	make options none; V="/Volumes/Jb options"; I="$W/options.dmg"; mkdir at
	C hdiutil attach -noverify -nobrowse -readonly -mountpoint "$W/at" "$I"; mount | grep "$W/at "; C ls at; C hdiutil detach "$W/at"; C ls at
	C hdiutil attach -noverify -nomount "$I"; D=$(info "$I" | awk '/^\/dev/ { print $1; exit }'); C ls "$V"; dd if="$D" bs=512 skip=2 count=1 2> /dev/null | head -c 2; echo; C dd if=/dev/zero of="$D" count=1; C diskutil mount "$D"; C hdiutil detach "$D"; C ls "$V"
	mkdir any; C hdiutil attach -quiet -noverify -nobrowse -mountrandom "$W/any" "$I"; ls any/*; C hdiutil detach -quiet any/*; C hdiutil attach "$I"; C hdiutil detach "$V"; C hdiutil verify "$I"
	C hdiutil attach -noverify "$I"; C diskutil eject "$V"; C hdiutil attach -noverify "$I"; C umount "$V"; info "$I"; C diskutil eject "$(info "$I" | awk '/^\/dev/ { print $1; exit }')"; info "$I"
}
wrong() {
	make wrong none; V="/Volumes/Jb wrong"; C hdiutil attach missing.dmg; head -c 3000 wrong.dmg > short.dmg; C hdiutil attach short.dmg; echo text > text.dmg; C hdiutil attach text.dmg; : > empty.dmg; C hdiutil attach empty.dmg
	cp wrong.dmg bad.dmg; printf xxxxxxxxxxxxxxxx | dd of=bad.dmg bs=1 seek=700 conv=notrunc 2> /dev/null; C hdiutil attach bad.dmg; C hdiutil detach "/Volumes/none"; C hdiutil detach /dev/disk77; chmod 000 wrong.dmg; C hdiutil attach wrong.dmg
}
flagged() {
	make flagged guid; V="/Volumes/Jb flagged"; xattr -w com.apple.quarantine '0083;65000000;Safari;' flagged.dmg; C hdiutil attach -noverify "$W/flagged.dmg"; mount | grep "Jb flagged"; C xattr -p com.apple.quarantine "$V/file"
	cp "$V/file" out; C xattr -p com.apple.quarantine out; ditto "$V/App.app" Out.app; C xattr -p com.apple.quarantine Out.app Out.app/Contents/MacOS/App; C ditto --noqtn "$V/file" bare; C xattr -p com.apple.quarantine bare; C hdiutil detach "$V"
}
ends() { # the process that serves an image is killed: the disk goes, and its volume
	make ends guid; V="/Volumes/Jb ends"; C hdiutil attach -noverify "$W/ends.dmg"; kill -9 "$(info "$W/ends.dmg" | awk '/^process ID/ { print $4 }')"; for i in $(seq 50); do mount | grep -q "Jb ends" || [ -n "$(info "$W/ends.dmg" 2>&1)" ] || break; sleep 0.2; done; mount | grep "Jb ends"; C ls "$V"; info "$W/ends.dmg"
	C hdiutil attach -noverify "$W/ends.dmg"; C cat "$V/file"; C hdiutil detach "$V"
}
looked() { # a volume that other programs ask about all the time (is there a file? none is opened) goes all the same; attached twice, and with a file open
	make looked none; V="/Volumes/Jb looked"; for i in 1 2 3; do (while [ ! -e end ]; do [ -e "$V/file" ]; [ -e "$V/none" ]; done) & done
	for i in 1 2 3 4 5; do C hdiutil attach -noverify "$W/looked.dmg"; C hdiutil detach "$V"; done; : > end; wait
	C hdiutil attach -noverify "$W/looked.dmg"; C hdiutil attach -noverify -nobrowse "$W/looked.dmg"; exec 9< "$V/file"; C hdiutil detach "$V"; C umount "$V"; exec 9<&-; C hdiutil detach "$V"
}

W=$(mktemp -d /tmp/disk-images.XXXXXX) && cd "$W" || exit 2; trap 'cd /; for v in /Volumes/"Jb "*; do [ ! -d "$v" ] || hdiutil detach -quiet -force "$v"; done; rm -rf "$W"' EXIT
printf '#include <stdio.h>\nint main(void) { puts("the program runs"); }\n' > program.c && xcrun clang -o program program.c && xcrun swiftc -o map "$here/disk-image-map.swift" || exit 2
for part in $parts; do (mkdir "$part.d" && $part) 2>&1 | tidy > "$part.txt" & done; wait
for part in $parts; do echo "== $part"; cat "$part.txt"; done > all.txt
[ "$1" != --print ] || { cat all.txt; exit 0; }
diff "$here/disk-images.mac.txt" all.txt && echo "ok    disk images: $(wc -l < all.txt | tr -d ' ') lines, all as on a Mac" || exit 1
"$here/disk-image-flag.sh" "$W/flagged.dmg" "/Volumes/Jb flagged"
