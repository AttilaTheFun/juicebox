#!/bin/bash
# What becomes of the keychains when macOS stops and starts again. The one that goes by a program's signature starts empty: its keys
# are in iokitd's memory alone (iokitd, src/KeyStore.mm). The older ones keep what they have: a certificate in System.keychain, the
# trust set for it, and an item in the login keychain. Run on Linux, in the checkout; it boots again.
set -uo pipefail
U=${DPREFIX:-$HOME/.macos-prefix}; bad=0; name="juicebox keychain test $$"
is() { local what=$1; shift; if "$@"; then echo "ok    $what"; else echo "BAD    $what"; bad=1; fi; }
none() { ! ps -eo args= | grep -qE "(^|/)$1( |\$)"; }
in_macos() { juicebox-ci run --timeout 60 "$@"; }
databases() { find "$U/Users/tester/Library/Keychains" "$U/Library/Keychains" -maxdepth 2 -type f \( -name 'keychain-2.db*' -o -name 'system-keychain-2.db*' \); }
old() { local f; while read -r f; do [ "$(head -c 3 "$f")" != old ] || return 0; done < <(databases); return 1; }
older_ones_are_there() {
	in_macos -- /bin/bash -c 'security find-certificate -c "$1" /Library/Keychains/System.keychain > /dev/null && security verify-cert -c /private/var/tmp/keychain-kept.pem > /dev/null 2>&1 &&
		[ "$(security find-generic-password -a test -s "$1" -w login.keychain-db)" = first ]' kept "$name"
}
juicebox-ci up || exit 2
# (macOS saves a keychain through a file beside it that is there for some milliseconds, login.keychain-dbsb-<16 digits>-<6 letters>)
keychains() { ls "$U/Users/tester/Library/Keychains" | grep "keychain-db" | grep -vxE '[a-zA-Z_0-9]+\.keychain-dbsb-[0-9a-f]{16}-[A-Za-z0-9]{6}'; }
before=$(keychains)
in_macos --root -- /bin/bash -c 'cd "$(mktemp -d)" && openssl req -x509 -newkey rsa:2048 -nodes -keyout key.pem -out cert.pem -days 30 -subj "/CN=$1" 2> /dev/null &&
	security add-trusted-cert -d -r trustRoot -k /Library/Keychains/System.keychain cert.pem && cp cert.pem /private/var/tmp/keychain-kept.pem && chmod 644 /private/var/tmp/keychain-kept.pem' keep "$name" || exit 2
in_macos -- security add-generic-password -a test -s "$name" -w first login.keychain-db || exit 2
is "a trusted certificate in System.keychain and an item in the login keychain" older_ones_are_there
juicebox-ci down
is "after down nothing of the key store and the keychain's service runs" eval 'none iokitd && none secd && none securityd'
databases | while read -r f; do echo old > "$f"; done
is "(databases of before, marked as old)" old
juicebox-ci up || exit 2
sleep 10
is "after up the databases are new ones" eval '[ -n "$(databases)" ] && ! old'
is "the certificate, its trust and the item are still there" older_ones_are_there
is "and the login keychain wasn't put aside" [ "$(keychains)" = "$before" ]
in_macos -- /usr/bin/pkill -x secd; sleep 2
is "the keychain's service comes back when it is ended" in_macos -- tools/calls/keychain.sh
in_macos --root -- security delete-certificate -t -c "$name" /Library/Keychains/System.keychain
in_macos -- security delete-generic-password -a test -s "$name" login.keychain-db > /dev/null
exit $bad
