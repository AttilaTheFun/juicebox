#!/bin/bash
# A lease of the `juicebox` image made ready for the harness (about 10 minutes, most of it Bazel's first fetch):
#   setup.sh             the juicebox checkout at a branch (BRANCH, default main) built and installed; the UI test
#                        project and the test programs copied in for the user; Bazel and Visor's checkout in the root's
#                        prefix for runs/visor-build.sh
#   setup.sh receive <directory>   one tar stream from the lease's port 9099 into the directory (refs.sh sends one)
set -e
if [ "$1" = receive ]; then
	mkdir -p "$2"
	exec python3 -c '
import socket, subprocess, sys
s = socket.socket(); s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1); s.bind(("0.0.0.0", 9099)); s.listen(1)
c, _ = s.accept(); p = subprocess.Popen(["tar", "-x", "-C", sys.argv[1]], stdin=subprocess.PIPE)
while True:
    b = c.recv(1 << 20)
    if not b: break
    p.stdin.write(b)
p.stdin.close(); sys.exit(p.wait())' "$2"
fi
# compare.py reads the shots with numpy and Pillow, which the image does not have (apt's packages go with a restart)
python3 -c "import numpy, PIL" 2>/dev/null || { apt-get -qq update && apt-get -qq install -y python3-numpy python3-pil > /dev/null; }
J=${JUICEBOX:-/root/juicebox}; P=${DPREFIX:-/root/.macos-prefix}; T=$P/Users/tester
# tester's sudo asks nothing, as a Nimbus Mac VM's runner's (make-user.py --sudo-nopasswd does it in a new root;
# this, in a root made before that)
SUDOERS=${ROOT:-/root/macos2/root}/private/etc/sudoers.d/tester
[ -f "$SUDOERS" ] || { mkdir -p "$(dirname "$SUDOERS")" && echo "tester ALL=(ALL) NOPASSWD: ALL" > "$SUDOERS" && chown 0:0 "$SUDOERS" && chmod 440 "$SUDOERS"; }
cd "$J" && git fetch -q origin && git checkout -q -B run "origin/${BRANCH:-main}" && git log --oneline -1
# The checkout has just replaced this file, which bash is still reading: the rest is run from the new one, once
# (otherwise the rest of the old file runs, at the new file's offsets: an image's older setup.sh left out what the
# new one copies)
[ -z "$JUICEBOX_SETUP_AGAIN" ] && JUICEBOX_SETUP_AGAIN=1 exec bash "$J/tools/harness/setup.sh" "$@"
bash install.sh > /root/install.log 2>&1 || { echo "install.sh failed: /root/install.log"; exit 1; }
# (a failed build ends install.sh with an error, above: build-darling.sh's second ninja pass must succeed. Its first pass
# fails on purpose for Ruby's bundles, which link against CFNetwork before it is built, and the log has those
# failures, and warnings that name selectors such as "…filterResourceFork:error:": so only a Python edit's failure,
# which install.sh does not stop for, is looked for here)
! grep -q "AssertionError" /root/install.log || { echo "install.sh reported errors: /root/install.log"; exit 1; }
mkdir -p "$T" /root/shots
# Bazel's system rc (tools/harness/bazel.bazelrc: a disk cache in the lease, --config=nosandbox), into the root so that
# a saved image has it
install -m 644 -o 0 -g 0 "$J/tools/harness/bazel.bazelrc" "${ROOT:-/root/macos2/root}/private/etc/bazel.bazelrc"
rm -rf "$T/uitest" && cp -R "$J/tools/uitest" "$T/uitest"
cp "$J"/tools/threads/*.c "$J"/tools/calls/*.c "$J"/tools/signals/*.c "$J"/tools/processes/*.c "$T/"
cp "$J"/tools/calls/*.sh "$T/"
OWNER=$(stat -c %u:%g "$T")
if [ ! -x "$P/usr/local/bin/bazel" ]; then
	mkdir -p "$P/usr/local/bin"
	curl -fsSL -o "$P/usr/local/bin/bazel" https://github.com/bazelbuild/bazel/releases/download/9.3.1/bazel-9.3.1-darwin-arm64
	chmod +x "$P/usr/local/bin/bazel"
fi
if [ ! -d "$T/visor/.git" ]; then
	git clone -q https://github.com/AttilaTheFun/visor.git "$T/visor"
	git -C "$T/visor" checkout -q "${VISOR_COMMIT:-643d19aae8c69cad86a6f6f8d2354e5b901fc586}"
fi
chown -R "$OWNER" "$T/uitest" "$T/visor" "$T"/*.c
echo "ready"
