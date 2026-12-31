#!/bin/bash
# More of what becomes of a flag (quarantine-more.c), in one place after another: what a program without a flag, one with its own
# and a sandboxed one change; and whether a flagged script or library is let in. quarantine-more.mac.txt is its output on macOS
# 27.0.1, and quarantine.sh compares. In macOS, in a desktop session.
here=$(cd "$(dirname "$0")" && pwd); id=dev.juicebox.qmore; W=$(mktemp -d "$HOME/qmore.XXXXXX"); trap 'pkill -f "$W/"; rm -rf "$W"' EXIT; cd "$W" || exit 100
L() { local s=$1; shift; perl -e 'alarm shift; exec @ARGV or print "  $!\n"' "$s" "$@"; }
xcrun clang -w -O1 -o plain "$here/quarantine-more.c" -lquarantine || xcrun clang -w -O1 -undefined dynamic_lookup -o plain "$here/quarantine-more.c" || exit 100
printf '<?xml version="1.0"?><plist version="1.0"><dict><key>CFBundleIdentifier</key><string>%s</string><key>CFBundleName</key><string>qmore</string></dict></plist>' $id > i.plist; printf '<?xml version="1.0"?><plist version="1.0"><dict><key>com.apple.security.app-sandbox</key><true/></dict></plist>' > e.plist
xcrun clang -w -O1 -Wl,-sectcreate,__TEXT,__info_plist,i.plist -o boxed "$here/quarantine-more.c" -lquarantine || xcrun clang -w -O1 -undefined dynamic_lookup -Wl,-sectcreate,__TEXT,__info_plist,i.plist -o boxed "$here/quarantine-more.c"; codesign -f -s - -i $id --entitlements e.plist boxed 2> /dev/null
fill() { mkdir -p "$1"; for i in 0 1 2; do for n in read opened-to-write written truncate-by-path ftruncate chmod chmod-same utimes setxattr chflags flock renamed linked mapped; do printf old > "$1/$i-$n"; chmod 644 "$1/$i-$n"; case $i in 1) xattr -w com.apple.quarantine '0083;65000000;Safari;' "$1/$i-$n";; 2) xattr -w com.apple.quarantine '00c3;65000000;Safari;ABCD' "$1/$i-$n";; esac; done; done; }
echo "== plain"; mkdir w; fill w/f; L 40 ./plain x "$W/w" f
echo "== its own flag, more than once"; L 20 ./plain twice
L 20 ./boxed x / none > /dev/null 2>&1; box="$HOME/Library/Containers/$id/Data/tmp/w"; mkdir -p "$box"; fill "$box/f"; echo "== boxed"; L 40 ./boxed x "$box" f
echo "== a flagged script"; for f in none 0083 0081 00c3 0086 0004; do printf '#!/bin/sh\necho "  ran"\n' > s$f; chmod +x s$f; [ $f = none ] || xattr -w com.apple.quarantine "$f;65000000;Safari;" s$f; echo " $f"; L 10 ./s$f; echo "  status $?"; L 10 /bin/sh ./s$f; echo "  through sh: status $?"; done 2>&1
echo "== a flagged library"; echo 'int f(void) { return 7; }' > l.c; for f in none 0083 0081 00c3 0086; do xcrun clang -dynamiclib -o l$f.dylib l.c; [ $f = none ] || xattr -w com.apple.quarantine "$f;65000000;Safari;" l$f.dylib; echo " $f"; L 8 ./plain lib ./l$f.dylib; echo "  status $?"; done 2>&1 | sed "s#$W#…#g"
rm -rf "$HOME/Library/Containers/$id" 2> /dev/null
