#!/bin/bash
# Copies of the system's own programs: which start, and which are ended because they are tied to the system volume, as on a Mac (its
# lines, macOS 27.0.1, are below). In macOS:
#   juicebox-ci run --timeout 120 -- tools/calls/launch-list.sh             compares, and exits with 0 when every line is the Mac's
#   tools/calls/launch-list.sh --print                                      prints its lines instead
# --wait: no list of the system's programs here (an image from before it): only that the originals start is looked at.
list=/usr/standalone/firmware/system.trustcache
W=$(mktemp -d /tmp/launch-list.XXXXXX) && cd "$W" || exit 2; trap 'cd /; rm -rf "$W"' EXIT
# (137: ended by the kernel. What a program says with another status is its own affair, and one that goes on has started)
starts() { perl -e 'alarm 5; exec { $ARGV[0] } @ARGV' "$@" < /dev/null > /dev/null 2>&1; [ $? = 137 ] && echo ended || echo starts; }
{
	mkdir folder; mkdir -p An.app/Contents/MacOS
	for program in /bin/echo /bin/ls /bin/ps /bin/cat /bin/sh /bin/bash /bin/cp /bin/chmod /bin/zsh /usr/bin/env /usr/bin/awk /usr/bin/ditto /usr/bin/sed /usr/bin/ssh /bin/launchctl /sbin/fsck /bin/date /usr/bin/true /usr/bin/perl; do
		arguments=; case $program in */sh | */bash | */zsh) arguments="-c :" ;; */ssh) arguments=-V ;; */sed | */awk) arguments=1 ;; esac
		cp "$program" folder/; cp "$program" An.app/Contents/MacOS/; ln -s "$program" "folder/link to ${program##*/}"; cp "$program" other && codesign -f -s - other 2> /dev/null
		echo "$program: $(starts "$program" $arguments), a copy $(starts "folder/${program##*/}" $arguments), in an app $(starts "An.app/Contents/MacOS/${program##*/}" $arguments), by a link $(starts "folder/link to ${program##*/}" $arguments), signed anew $(starts ./other $arguments)"
	done
	# (of apps and helpers, their copies)
	for program in "/System/Applications/Calculator.app/Contents/MacOS/Calculator" "/System/Library/CoreServices/Script Menu.app/Contents/MacOS/Script Menu" /System/Library/CoreServices/OSDUIHelper.app/Contents/MacOS/OSDUIHelper /System/Library/PrivateFrameworks/KerberosHelper/Helpers/DiskUnmountWatcher /System/Library/PrivateFrameworks/SkyLight.framework/Versions/A/Resources/WSInfo; do
		cp "$program" other; echo "${program##*/}, a copy: $(starts ./other)"
	done
	cp -R /System/Applications/Calculator.app Copy.app; open -g Copy.app 2> /dev/null; sleep 3; echo "a copied app, opened: $(pkill -f Copy.app/Contents/MacOS && echo starts || echo ended)"
	for tool in clang git swiftc; do
		cp "$(xcrun -f $tool)" "folder/$tool"; echo "Xcode's $tool, a copy: $(starts "folder/$tool" --version)"
	done
} > all.txt 2>&1
[ "$1" != --print ] || { cat all.txt; exit 0; }
if [ ! -f $list ]; then
	[ "$1" = --wait ] || { echo "WRONG no $list: the image was made without it"; exit 1; }
	! grep -v "^Xcode's\|^[^:]*: starts" all.txt || exit 1
	echo "ok    launch list: none here; the system's programs start"; exit 0
fi
sed '1,/^exit #/d' "$0" > "$W/mac.txt"; diff mac.txt all.txt && echo "ok    launch list: $(wc -l < all.txt | tr -d ' ') lines, all as on a Mac"
exit # what a Mac says:
/bin/echo: starts, a copy ended, in an app ended, by a link starts, signed anew starts
/bin/ls: starts, a copy ended, in an app ended, by a link starts, signed anew starts
/bin/ps: starts, a copy ended, in an app ended, by a link starts, signed anew starts
/bin/cat: starts, a copy ended, in an app ended, by a link starts, signed anew starts
/bin/sh: starts, a copy ended, in an app ended, by a link starts, signed anew starts
/bin/bash: starts, a copy ended, in an app ended, by a link starts, signed anew starts
/bin/cp: starts, a copy ended, in an app ended, by a link starts, signed anew starts
/bin/chmod: starts, a copy ended, in an app ended, by a link starts, signed anew starts
/bin/zsh: starts, a copy ended, in an app ended, by a link starts, signed anew starts
/usr/bin/env: starts, a copy ended, in an app ended, by a link starts, signed anew starts
/usr/bin/awk: starts, a copy ended, in an app ended, by a link starts, signed anew starts
/usr/bin/ditto: starts, a copy ended, in an app ended, by a link starts, signed anew starts
/usr/bin/sed: starts, a copy ended, in an app ended, by a link starts, signed anew starts
/usr/bin/ssh: starts, a copy ended, in an app ended, by a link starts, signed anew starts
/bin/launchctl: starts, a copy ended, in an app ended, by a link starts, signed anew starts
/sbin/fsck: starts, a copy ended, in an app ended, by a link starts, signed anew starts
/bin/date: starts, a copy starts, in an app starts, by a link starts, signed anew starts
/usr/bin/true: starts, a copy starts, in an app starts, by a link starts, signed anew starts
/usr/bin/perl: starts, a copy starts, in an app starts, by a link starts, signed anew starts
Calculator, a copy: ended
Script Menu, a copy: ended
OSDUIHelper, a copy: ended
DiskUnmountWatcher, a copy: ended
WSInfo, a copy: ended
a copied app, opened: ended
Xcode's clang, a copy: starts
Xcode's git, a copy: starts
Xcode's swiftc, a copy: starts
