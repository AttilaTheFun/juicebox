#!/bin/bash
# Which entitlements may a program ask for whose signature is ad hoc (and that so has no profile)? Each one alone, in a program of
# its own: does it start? Line by line as on a Mac (entitlements.mac.txt is this script's output on macOS 27.0.1). In macOS:
#   juicebox-ci run --timeout 120 -- tools/calls/entitlements.sh        compares, and exits with 0 when every line is the Mac's
#   tools/calls/entitlements.sh --print                                 prints its lines instead
#   tools/calls/entitlements.sh --simulator <a booted one> [--print]    the same for a simulator's programs (entitlements-simulator.mac.txt)
here=$(cd "$(dirname "$0")" && pwd); W=$(mktemp -d /tmp/entitlements.XXXXXX) && cd "$W" || exit 2; trap 'cd /; rm -rf "$W"' EXIT
echo 'int main(void) { return 0; }' > p.c && xcrun clang -o p p.c || exit 2
n=0; try() { # <key> <value>...
	local key=$1 value status said=; shift
	for value; do
		n=$((n+1)); cp p "p$n"; printf '<plist version="1.0"><dict><key>%s</key>%s</dict></plist>\n' "$key" "$value" > e.plist
		codesign -s - -f -i "dev.juicebox.p$n" --entitlements e.plist "p$n" 2> /dev/null || { said="$said, not signed"; continue; }
		status=$( { "./p$n"; echo $?; } 2> /dev/null); said="$said, $status"
	done; echo "$key: ${said#, }"
}
if [ "$1" = --simulator ]; then
	sim=$2; sdk=$(xcrun --sdk iphonesimulator --show-sdk-path) || exit 2
	printf '#include <stdio.h>\nint main(void) { puts("ran"); return 0; }\n' > p.c && xcrun clang -target arm64-apple-ios27.0-simulator -isysroot "$sdk" -o p p.c || exit 2
	in_simulator() { # <name> <the list's contents> [app]: started alone, and as an app that is installed and launched
		n=$((n+1)); rm -rf S.app; mkdir S.app; cp p "p$n"; cp p S.app/S; printf '<plist version="1.0"><dict>%s</dict></plist>\n' "$2" > e.plist
		printf '<plist version="1.0"><dict><key>CFBundleIdentifier</key><string>dev.juicebox.s%s</string><key>CFBundleExecutable</key><string>S</string><key>CFBundlePackageType</key><string>APPL</string><key>CFBundleVersion</key><string>1</string><key>CFBundleShortVersionString</key><string>1</string><key>MinimumOSVersion</key><string>27.0</string></dict></plist>\n' $n > S.app/Info.plist
		codesign -s - -f -i "dev.juicebox.p$n" --entitlements e.plist "p$n" 2> /dev/null; codesign -s - -f --entitlements e.plist S.app 2> /dev/null
		local said; said=$(xcrun simctl spawn "$sim" "$W/p$n" 2> /dev/null) || said=refused
		[ "$3" = app ] || { echo "$1: $said"; return; }
		xcrun simctl install "$sim" S.app > /dev/null 2>&1; said="$said; an app: installed, $?"
		# (a simulator's first launch can take a minute, more on a busy machine. One that never answers isn't refused)
		perl -e 'alarm 240; exec @ARGV' xcrun simctl launch --console "$sim" "dev.juicebox.s$n" > launched 2>&1; local status=$?
		if grep -q '^ran' launched; then said="$said, ran"; elif [ $status = 142 ]; then said="$said, no answer in 240 s"; else said="$said, refused"; fi
		xcrun simctl uninstall "$sim" "dev.juicebox.s$n" > /dev/null 2>&1; echo "$1: $said"
	}
	{
	in_simulator "none" '' app
	in_simulator "com.apple.security.get-task-allow" '<key>com.apple.security.get-task-allow</key><true/>' app
	in_simulator "get-task-allow" '<key>get-task-allow</key><true/>' app
	in_simulator "com.apple.developer.team-identifier" '<key>com.apple.developer.team-identifier</key><string>TEAM</string>'
	in_simulator "application-identifier" '<key>application-identifier</key><string>TEAM.dev.juicebox.s</string>'
	in_simulator "keychain-access-groups" '<key>keychain-access-groups</key><array><string>TEAM.dev.juicebox.s</string></array>'
	in_simulator "aps-environment" '<key>aps-environment</key><string>development</string>'
	in_simulator "dev.juicebox.x" '<key>dev.juicebox.x</key><true/>'
	} > all.txt
	[ "$3" != --print ] || { cat all.txt; exit 0; }
	diff "$here/entitlements-simulator.mac.txt" all.txt && echo "ok    entitlements in a simulator: $(wc -l < all.txt | tr -d ' ') lines, all as on a Mac"; exit
fi
T='<true/>' F='<false/>' S='<string>x</string>' A='<array><string>x</string></array>' N='<integer>1</integer>'
{
echo "== true, false, a string, a list, a number"
for key in com.apple.security com.apple.security. com.apple.security.x com.apple.security.private.x com.apple.securityx com.apple.Security.x \
	com.apple.application-identifier com.apple.application-identifier.x com.apple.application-identifiers application-identifier \
	get-task-allow get-task-allow.x get-task-allowed com.apple.developer.team-identifier com.apple.developer.x com.apple.developer. \
	com.apple.private.x com.apple.x x '' dev.juicebox.x task_for_pid-allow platform-application; do try "$key" "$T" "$F" "$S" "$A" "$N"; done
echo "== true, a list"
for key in com.apple.security.get-task-allow com.apple.security.cs.allow-jit com.apple.security.cs.allow-unsigned-executable-memory com.apple.security.cs.allow-dyld-environment-variables \
	com.apple.security.cs.disable-library-validation com.apple.security.cs.disable-executable-page-protection com.apple.security.cs.debugger com.apple.security.cs.jit-write-allowlist \
	com.apple.security.application-groups com.apple.security.inherit com.apple.security.automation.apple-events com.apple.security.scripting-targets com.apple.security.print \
	com.apple.security.network.client com.apple.security.network.server com.apple.security.device.camera com.apple.security.device.audio-input com.apple.security.device.usb com.apple.security.device.bluetooth \
	com.apple.security.files.user-selected.read-write com.apple.security.files.all com.apple.security.personal-information.location com.apple.security.temporary-exception.mach-lookup.global-name \
	com.apple.security.exception.mach-lookup.global-name com.apple.security.iokit-user-client-class com.apple.security.system-groups com.apple.security.hypervisor com.apple.security.virtualization com.apple.security.smartcard \
	com.apple.security.hardened-process com.apple.security.enhanced-security-version com.apple.security.attestation.access com.apple.security.system-extension.redistributable \
	com.apple.vm.networking com.apple.vm.hypervisor com.apple.vm.device-access com.apple.rootless.install com.apple.system-task-ports com.apple.managed.vm.networking \
	com.apple.developer.icloud-services com.apple.developer.associated-domains com.apple.developer.endpoint-security.client com.apple.developer.system-extension.install com.apple.developer.networking.networkextension \
	com.apple.developer.applesignin com.apple.developer.aps-environment aps-environment com.apple.developer.kernel.increased-memory-limit com.apple.developer.driverkit keychain-access-groups inter-app-audio beta-reports-active \
	com.apple.private.tcc.allow com.apple.private.security.no-sandbox com.apple.private.nullfs_allow com.apple.trust-settings.admin seatbelt-profiles; do try "$key" "$T" "$A"; done
echo "== two at once"
two() { n=$((n+1)); cp p "p$n"; printf '<plist version="1.0"><dict>%s</dict></plist>\n' "$2" > e.plist; codesign -s - -f -i "dev.juicebox.p$n" --entitlements e.plist "p$n" 2> /dev/null; echo "$1: $( { "./p$n"; echo $?; } 2> /dev/null)"; }
two "none" ''
two "two free ones" "<key>com.apple.security.x</key>$T<key>com.apple.application-identifier</key>$S"
two "a free one and get-task-allow" "<key>com.apple.security.x</key>$T<key>get-task-allow</key>$T"
two "a free one and another" "<key>com.apple.security.x</key>$T<key>dev.juicebox.x</key>$T"
two "another and a free one" "<key>dev.juicebox.x</key>$T<key>com.apple.security.x</key>$T"
two "an app's three" "<key>com.apple.application-identifier</key><string>TEAM.dev.juicebox.p</string><key>com.apple.developer.team-identifier</key><string>TEAM</string><key>com.apple.security.get-task-allow</key>$T"
} > all.txt
[ "$1" != --print ] || { cat all.txt; exit 0; }
diff "$here/entitlements.mac.txt" all.txt && echo "ok    entitlements: $(wc -l < all.txt | tr -d ' ') lines, all as on a Mac"
