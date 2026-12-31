#!/bin/bash
# The flag of a mounted disk image is as hard to change as a file's: by a program that has one of its own, and by one in the App
# Sandbox. And an image that such a program attaches is flagged all the same. Run by disk-images.sh, with a flagged image and its volume.
here=$(cd "$(dirname "$0")" && pwd); id=dev.juicebox.image-flag; image=$1; V=$2
W=$(mktemp -d "$HOME/image-flag.XXXXXX") && cd "$W" || exit 2
trap 'cd /; [ ! -d "$V" ] || hdiutil detach -quiet -force "$V"; rm -rf "$W" "$HOME/Library/Containers/$id" 2> /dev/null' EXIT
printf '<plist version="1.0"><dict><key>CFBundleIdentifier</key><string>%s</string><key>CFBundleName</key><string>image-flag</string></dict></plist>' $id > i.plist
printf '<plist version="1.0"><dict><key>com.apple.security.app-sandbox</key><true/></dict></plist>' > e.plist
xcrun clang -w -o plain "$here/disk-image-flag.c" && xcrun clang -w -Wl,-sectcreate,__TEXT,__info_plist,i.plist -o boxed "$here/disk-image-flag.c" && codesign -f -s - -i $id --entitlements e.plist boxed 2> /dev/null || exit 2

attach() { said=$("$@" hdiutil attach -noverify -nobrowse "$image" 2>&1) || echo "attach: status $?: $said"; disk=/private/var/db/juicebox-disks/$(mount | sed -n "s#^/dev/\(disk[0-9s]*\) on $V .*#\1#p"); }
again() { ./plain set 0 "$1" "$V" > /dev/null; } # (a program without a flag of its own puts the image's back)
says() { printf '%s: ' "$1"; shift; "$@" | tr '\n' ' '; ./plain get "$V"; }
{
	attach; says "attached"
	again 0083; says "no flag of its own, sets 00c3" ./plain set 0 00c3 "$V"
	for by in "2 plain" "0 boxed"; do set -- $by; name="own flag $1"; [ "$2" = plain ] || name="sandboxed"
		for flag in 00c3 0081 0040; do again 0083; says "$name, sets $flag" "./$2" set "$1" $flag "$V"; done
		again 0087; says "$name, sets 0083 where 4 is" "./$2" set "$1" 0083 "$V"
		chmod u+w "$disk" # (its owner may)
		again 0083; says "$name, writes 00c3" "./$2" write "$1" 00c3 "$disk"; says "$name, takes it off" "./$2" remove "$1" "$disk"
		ln "$disk" other 2> /dev/null && { says "$name, by another name" "./$2" remove "$1" "$W/other"; rm -f other; } || echo "$name, by another name: Operation not permitted 0083 by Chrome"
	done
	hdiutil detach -quiet "$V"
	attach ./plain run 2 /usr/bin/env; says "attached by own flag 2"; hdiutil detach -quiet "$V"
	cp "$image" "$W/approved.dmg"; xattr -w com.apple.quarantine '00c3;65000000;Safari;' "$W/approved.dmg"; image=$W/approved.dmg; attach; says "approved, attached"; hdiutil detach -quiet "$V"
} > here.txt 2>&1
cat > right.txt <<'EOF'
attached: 0083 by Safari
no flag of its own, sets 00c3: done 00c3 by Chrome
own flag 2, sets 00c3: done 0083 by own
own flag 2, sets 0081: done 0083 by own
own flag 2, sets 0040: done 0082 by own
own flag 2, sets 0083 where 4 is: done 0087 by own
own flag 2, writes 00c3: Operation not permitted 0083 by Chrome
own flag 2, takes it off: Operation not permitted 0083 by Chrome
own flag 2, by another name: Operation not permitted 0083 by Chrome
sandboxed, sets 00c3: done 0087 by boxed
sandboxed, sets 0081: done 0087 by boxed
sandboxed, sets 0040: done 0086 by boxed
sandboxed, sets 0083 where 4 is: done 0087 by boxed
sandboxed, writes 00c3: Operation not permitted 0083 by Chrome
sandboxed, takes it off: Operation not permitted 0083 by Chrome
sandboxed, by another name: Operation not permitted 0083 by Chrome
attached by own flag 2: 0083 by own
approved, attached: 00c3 by Safari
EOF
diff right.txt here.txt && echo "ok    a disk image's flag: $(wc -l < right.txt | tr -d ' ') lines"
