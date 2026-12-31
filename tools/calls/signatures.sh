#!/bin/bash
# What happens at launch, and at dlopen, with a program, library or app whose signature is missing, wrong or asks for too much: own small
# programs with ad hoc signatures. signatures.mac.txt is its output on macOS 27.0.1. In macOS, in a desktop session:
#   juicebox-ci run --timeout 240 -- tools/calls/signatures.sh          compares
#   tools/calls/signatures.sh print                                     says the lines
# Exit status 0 when every line is the Mac's, but for what `open` answers for an app that starts on neither (counted).
here=$(cd "$(dirname "$0")" && pwd)
if [ "$1" != print ]; then
	"$0" print > /tmp/signatures.$$
	paste -d '\n' "$here/signatures.mac.txt" /tmp/signatures.$$ | awk '
		function rest(line) { sub(/with open: status [0-9]+/, "with open:", line); return line }
		NR % 2 { mac = $0; next }
		$0 == mac { same++; next }
		/didn.t run/ && rest($0) == rest(mac) { open++; next }
		{ print "WRONG: a Mac:", mac; print "        here:", $0; bad = 1 }
		END { printf "%s %d lines, %d of them the Mac'"'"'s, %d where the app starts on neither but `open` answers otherwise\n", (bad ? "WRONG" : "ok   "), NR / 2, same, open; exit bad }'
	bad=$?; rm -f /tmp/signatures.$$; exit $bad
fi
W=$(mktemp -d "$HOME/signatures.XXXXXX"); trap 'pkill -f "$W/"; rm -rf "$W"' EXIT; cd "$W" || exit 100; id=dev.juicebox.signatures
cat > p.c <<'C'
#include <dlfcn.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
__attribute__((aligned(16384), noinline)) int unused_code(int x) { for (int i = 0; i < 4000; i++) x = x * 31 + i; __asm__ volatile(".space 40000"); return x; }
const char text[] = "MARK-IN-TEXT"; char data[40000] = "MARK-IN-DATA";
int main(int n, char **a) {
	setvbuf(stdout, 0, _IONBF, 0);
	if (n > 2 && !strcmp(a[1], "mark")) close(open(a[2], O_CREAT | O_WRONLY, 0644));
	if (n > 2 && !strcmp(a[1], "lib")) { void *l = dlopen(a[2], RTLD_NOW); if (!l) { printf("dlopen refused; "); return 3; } int (*f)(void) = dlsym(l, "f"); printf("dlopen ok; "); return f() == 7 ? 0 : 4; }
	if (n > 1 && !strcmp(a[1], "read")) printf("%s; ", text);
	if (n > 1 && !strcmp(a[1], "data")) printf("%s; ", data);
	printf("ran; "); return n > 100 ? unused_code(n) : 0; }
C
xcrun clang -O0 -w -o p p.c || exit 100; printf 'int f(void) { return 7; }\nconst char mark[] = "MARK-IN-LIB";' > l.c; xcrun clang -dynamiclib -o l.dylib l.c
change() { perl -0pi -e 's/'"$2"'/'"$3"'/' "$1"; } # (writes a new file: a new vnode)
try() { local name=$1 out s; shift; out=$( { perl -e 'alarm 20; exec @ARGV or print "$!\n"' "$@"; } 2>&1 ); s=$?; echo "  $name: ${out//$W/…} status $s"; }
sign() { codesign -f -s - "$@" 2> /dev/null; }
echo "== programs"
cp p a; try "the linker's signature" ./a
cp p b; sign b; try "ad hoc" ./b
cp p c; codesign --remove-signature c; try "no signature" ./c; echo "    codesign -v: $(codesign -v c 2>&1 | head -1)"
cp p d; sign d; change d MARK-IN-TEXT MARX-IN-TEXT; try "a changed byte in the first pages, not read" ./d; try "the same, read" ./d read; echo "    codesign -v: $(codesign -v d 2>&1 | head -1)"
cp p e; sign e; change e MARK-IN-DATA MARX-IN-DATA; try "a changed byte in data, not read" ./e; try "the same, read" ./e data
cp p f; sign f; cp f f2; perl -e 'open F, "+<", "f2"; seek F, -s F, 2; seek F, 0, 2; print F "xxxx"' ; try "bytes added at the end" ./f2
cp p g; sign g; ./g > /dev/null; perl -e 'open F, "+<", "g"; local $/; $_ = <F>; $i = index($_, "MARK-IN-TEXT"); seek F, $i, 0; print F "MARX"; close F'; try "changed in place after it ran" ./g read
cp p h; sign h; cat h > h2; chmod +x h2; try "a copy made with cat" ./h2
echo "== libraries"
cp l.dylib l1.dylib; try "the linker's signature" ./b lib ./l1.dylib
cp l.dylib l2.dylib; codesign --remove-signature l2.dylib; try "no signature" ./b lib ./l2.dylib
cp l.dylib l3.dylib; sign l3.dylib; change l3.dylib MARK-IN-LIB MARX-IN-LIB; try "a changed byte" ./b lib ./l3.dylib
cp p i; sign -o runtime i; try "hardened program" ./i; cp l.dylib l4.dylib; sign l4.dylib; try "hardened program, ad hoc library" ./i lib ./l4.dylib
ent() { printf '<?xml version="1.0" encoding="UTF-8"?><plist version="1.0"><dict>%s</dict></plist>' "$1" > e.plist; }
echo "== entitlements, ad hoc"
n=0; while IFS='|' read -r name body; do n=$((n+1)); cp p "e$n"; ent "$body"; sign --entitlements e.plist "e$n"; try "$name" "./e$n"; done <<'L'
get-task-allow|<key>com.apple.security.get-task-allow</key><true/>
an app group|<key>com.apple.security.application-groups</key><array><string>group.dev.juicebox.x</string></array>
keychain groups|<key>keychain-access-groups</key><array><string>dev.juicebox.x</string></array>
an application identifier|<key>com.apple.application-identifier</key><string>dev.juicebox.x</string>
iCloud containers|<key>com.apple.developer.icloud-container-identifiers</key><array><string>iCloud.dev.juicebox.x</string></array>
push|<key>com.apple.developer.aps-environment</key><string>development</string>
a private one of Apple's|<key>com.apple.private.security.no-sandbox</key><true/>
network extension|<key>com.apple.developer.networking.networkextension</key><array><string>packet-tunnel-provider</string></array>
hypervisor|<key>com.apple.security.hypervisor</key><true/>
virtual networking|<key>com.apple.vm.networking</key><true/>
an unknown one|<key>dev.juicebox.nothing</key><true/>
L
ent '<key>com.apple.security.juicebox</key><string>MARK-IN-LIST</string>'; cp p s; sign -i dev.juicebox.MARK-IN-NAME --entitlements e.plist s
cp s s1; change s1 MARK-IN-LIST MARX-IN-LIST; try "a changed byte in the list" ./s1
cp s s2; perl -0pi -e 's/(.*)MARK-IN-LIST/$1MARX-IN-LIST/s' s2; try "a changed byte in the list's second form" ./s2
cp s s3; change s3 'dev\.juicebox\.MARK-IN-NAME' dev.juicebox.MARX-IN-NAME; try "a changed name" ./s3
echo "== apps"
app() { mkdir -p "$1/Contents/MacOS" "$1/Contents/Resources"; cp p "$1/Contents/MacOS/p"; echo one > "$1/Contents/Resources/r"; printf '%s' "<?xml version=\"1.0\"?><plist version=\"1.0\"><dict><key>CFBundleExecutable</key><string>p</string><key>CFBundleIdentifier</key><string>$id.$2</string><key>CFBundlePackageType</key><string>APPL</string><key>LSUIElement</key><true/><key>Mark</key><string>one</string></dict></plist>" > "$1/Contents/Info.plist"; sign "$1"; }
both() { try "$1, by its path" "$2/Contents/MacOS/p" mark "$W/m1"; local s; perl -e 'alarm 25; exec @ARGV' open -n "$2" --args mark "$W/$3.ran" > said 2>&1; s=$?; for _ in 1 2 3 4 5; do [ -e "$3.ran" ] && break; sleep 1; done; echo "  $1, with open: status $s $(grep -o 'error -[0-9]*' said | head -1) $([ -e "$3.ran" ] && echo ran || echo "didn't run"); codesign -v: $(codesign -v --strict "$2" 2>&1 | head -1)"; }
app A.app a; both "good" A.app a
app B.app b; echo two > B.app/Contents/Resources/r; both "a changed resource" B.app b
app C.app c; echo x > C.app/Contents/Resources/new; both "an added resource" C.app c
app D.app d; sed -i '' 's/<string>one</<string>two</' D.app/Contents/Info.plist; both "a changed Info.plist" D.app d
app E.app e; change E.app/Contents/MacOS/p MARK-IN-TEXT MARX-IN-TEXT; both "a changed program" E.app e
app F.app f; codesign --remove-signature F.app; both "no signature" F.app f
app G.app g; rm -r G.app/Contents/_CodeSignature; both "no list of resources" G.app g
app H.app h; ent '<key>keychain-access-groups</key><array><string>dev.juicebox.x</string></array>'; sign --entitlements e.plist H.app; both "a restricted entitlement" H.app h
