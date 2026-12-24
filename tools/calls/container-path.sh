#!/bin/bash
# In macOS: a sandboxed program's container and its settings (container-path.c beside this). Exits with 1 on a difference.
set -e
here=$(cd "$(dirname "$0")" && pwd)
id=dev.juicebox.container-path
work=$(mktemp -d "$HOME/container-path.XXXXXX")
trap 'rm -rf "$work"' EXIT
# (not named Info.plist: the program that isn't sandboxed, beside it, would take it for its own)
cat > "$work/embedded.plist" <<P
<?xml version="1.0" encoding="UTF-8"?><plist version="1.0"><dict><key>CFBundleIdentifier</key><string>$id</string><key>CFBundleName</key><string>container-path</string></dict></plist>
P
cat > "$work/entitlements.plist" <<P
<?xml version="1.0" encoding="UTF-8"?><plist version="1.0"><dict><key>com.apple.security.app-sandbox</key><true/></dict></plist>
P
clang -framework CoreFoundation -lsandbox -o "$work/plain" "$here/container-path.c"
clang -framework CoreFoundation -lsandbox -Wl,-sectcreate,__TEXT,__info_plist,"$work/embedded.plist" -o "$work/sandboxed" "$here/container-path.c"
codesign -f -s - -i "$id" --entitlements "$work/entitlements.plist" "$work/sandboxed"
kept="$HOME/Library/Containers/$id/Data/Library/Preferences/$id"
# (through defaults: cfprefsd remembers a file that was only removed)
defaults delete "$HOME/Library/Preferences/$id" 2> /dev/null || true
defaults delete "$kept" 2> /dev/null || true
rm -f "$HOME/Library/Preferences/$id.plist" "$kept.plist"
echo "not sandboxed"; "$work/plain"
echo "sandboxed"; "$work/sandboxed" 0 "$$"
for i in 1 2 3 4 5 6 7 8 9 10; do
	[ -f "$kept.plist" ] && break
	sleep 1
done
[ ! -f "$HOME/Library/Preferences/$id.plist" ] || { echo "its settings are in ~/Library/Preferences: WRONG"; exit 1; }
[ -f "$kept.plist" ] || { echo "its settings are in neither place: WRONG"; exit 1; }
echo "its settings are in its container: ok"
