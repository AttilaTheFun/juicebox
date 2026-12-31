#!/bin/bash
# The keychain that goes by a program's signature: who may not use it, line by line as on a Mac (keychain.mac.txt is this script's
# output on macOS 27.0.1), with programs of our own (keychain.c), signed by nobody or ad hoc, each with other entitlements. And that
# no program gets a key of the key store below it by calling itself another's name (key-store.c). In macOS:
#   juicebox-ci run --timeout 120 -- tools/calls/keychain.sh        compares, and exits with 0 when all is as it should be
#   tools/calls/keychain.sh --print                                 prints its lines instead
here=$(cd "$(dirname "$0")" && pwd); W=$(mktemp -d /tmp/keychain.XXXXXX) && W=$(cd "$W" && pwd -P) && cd "$W" || exit 2; trap 'cd /; rm -rf "$W"' EXIT
questions() {
xcrun clang -O1 -w -framework Security -framework CoreFoundation -o plain "$here/keychain.c" || exit 2
S=dev.juicebox.keychain.$$; A=group.dev.juicebox.one; B=group.dev.juicebox.two
make() { # <name> <entitlement> <value as XML>...
	local n=$1; shift; { echo '<?xml version="1.0" encoding="UTF-8"?><plist version="1.0"><dict>'; while [ $# -gt 1 ]; do echo "<key>$1</key>$2"; shift 2; done; echo '</dict></plist>'; } > $n.plist
	cp plain $n; codesign -f -s - -i dev.juicebox.$n --entitlements $n.plist $n 2> /dev/null; }
ask() { local what=$1; shift; echo "$what: $( { "$@" 2> /dev/null; s=$?; [ $s = 0 ] || echo "status $s"; } 2> /dev/null | tr '\n' ' ' | sed 's/ $//')"; }
all="add read update read add delete read delete"
cp plain unsigned; codesign --remove-signature unsigned
cp plain adhoc; codesign -f -s - -i dev.juicebox.adhoc adhoc 2> /dev/null
make one com.apple.security.application-groups "<array><string>$A</string></array>"
make both com.apple.security.application-groups "<array><string>$A</string><string>$B</string></array>"
make two com.apple.security.application-groups "<array><string>$B</string></array>"
make named com.apple.application-identifier "<string>dev.juicebox.named</string>"
make team com.apple.application-identifier "<string>ABCDE12345.dev.juicebox.team</string>"
make claims keychain-access-groups "<array><string>$A</string></array>"
make boxed com.apple.security.app-sandbox "<true/>" com.apple.security.application-groups "<array><string>$A</string></array>"
ask "signed by nobody" ./unsigned $S $all
ask "ad hoc" ./adhoc $S $all
ask "ad hoc, names a group" ./adhoc $S -g $A $all
ask "claims keychain-access-groups" ./claims $S $all
ask "an application group" ./one $S $all
ask "an application group, named" ./one $S -g $A $all
ask "an application identifier" ./named $S $all
ask "an application identifier with a team" ./team $S $all
for a in unlocked unlocked-here first passcode; do ask "an application group, $a" ./one $S -a $a $all; done
echo "== one keeps something"; ask "one" ./one $S -g $A add read
ask "ad hoc asks" ./adhoc $S read update delete
ask "ad hoc asks, names the group" ./adhoc $S -g $A read update delete
ask "two asks" ./two $S read update delete
ask "two asks, names the group" ./two $S -g $A read update delete add
ask "one names another's group" ./one $S -g $B add read
ask "both asks" ./both $S read
ask "both asks, names the group" ./both $S -g $A read
ask "named asks, names the group" ./named $S -g $A read
ask "still there" ./one $S -g $A read
cp one again; codesign -f -s - -i dev.juicebox.again --entitlements one.plist again 2> /dev/null; ask "another program with the group" ./again $S -g $A read
ask "security, the other keychain" /usr/bin/security find-generic-password -s $S -w
ask "one removes it" ./one $S -g $A delete read
}
questions > all.txt
[ "$1" != --print ] || { cat all.txt; exit 0; }
diff "$here/keychain.mac.txt" all.txt || exit 1
echo "ok    the keychain: $(wc -l < all.txt | tr -d ' ') lines, all as on a Mac"
xcrun clang -O1 -framework IOKit -framework CoreFoundation -o key-store "$here/key-store.c" && ./key-store
