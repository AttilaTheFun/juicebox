#!/bin/bash
# build-ci.sh: Nimbus' CI image (local/ci:N) on a lease of nimbus-base, the public base (Nimbus' tools/images/nimbus-base:
# Ubuntu 26.04 arm64; Bazel, Swift, Waydroid with android-start, Chrome for Testing, arm64 Wine; Nimbus' own tool), with
# what every repository's jobs need beside it (Rosetta's amd64 libraries, isomer's packages, gh, buildah) and the private
# juicebox layer (macOS and iOS: Darling, applehost, mtlvk
# built here; Apple's root, its prefix and Xcode copied from a juicebox lease). The result is saved by Nimbus' admin
# (container-save) into Nimbus' own store only: it contains Apple's software and is never pushed anywhere.
#
# Lease it with a disk made at the LARGEST size any CI label asks for (Nimbus' `#ci` and `#ci-android` diskGigabytes),
# never less: Nimbus grows a lease's ext4 to the label's size, and an ext4 made at 320 GiB could not grow to 340 ("no
# room for 2720 groups' descriptors": ci:4, 2026-12-15, every CI container failed to start until the labels were set
# to 320). A label may ask for less than the image, never more. `record` writes the size into /etc/ci-image:
# `container_lease {image: <nimbus-base digest>, disk_gb: <the labels' largest>, cpus: 8, memory_gb: 16,
# virtualization: true, rosetta: true}`. Run as root, stage by stage or all:
#   build-ci.sh nodarwin        nimbus-base's darwin layer (agent-sim's Darling) out: juicebox's goes in its place
#   build-ci.sh packages        Rosetta's amd64 libraries, isomer's packages, gh, buildah, Pillow, Rust (for mtlvk)
#   build-ci.sh build_packages  what only juicebox's own builds need (Darling's and Mesa's headers and tools), in
#                               /opt/build-packages: tools/ci/with-build-packages shows them to a command
#   build-ci.sh juicebox [ref]  this repository at <ref> (default main) in /root/juicebox, built and installed
#                               (install.sh: Darling at DARLING_PIN, mtlvk, applehost); juicebox-ci on PATH
#                               (it runs `bazelrc` too: clang for Bazel in every repository, and plutil in /usr/bin)
#   build-ci.sh mesa            juicebox's lavapipe (Mesa with mesa/lavapipe-like-metal.patch) at /opt/juicebox-mesa,
#                               which boot.sh gives mtlvk (after build_packages and juicebox)
#   build-ci.sh apple           Apple's root and the prefix, received as one tar stream on port 9000 from a juicebox
#                               lease: there, `tar -C /root -cpf - --numeric-owner --xattrs --xattrs-include='*' --acls
#                               macos2 .macos-prefix > /dev/tcp/<this lease's address>/9000`
#   build-ci.sh android         Waydroid's cgroups read-write (Nimbus' #436), on a nimbus-base from before it
#   build-ci.sh gatekeeper <plist>  Gatekeeper's service in a root made before 2026-12-28 (after juicebox)
#   build-ci.sh launch_list     the system's list of its programs, from where each may start (after juicebox; Apple's CDN)
#   build-ci.sh glibc           noble's glibc (2.39) for mldr, from a juicebox lease on port 9001 (after juicebox)
#   build-ci.sh xcode <Xcode.app> <developer.tar> <runtime.tar> <metal.tar>
#                               another Xcode in the old one's place, on a lease of the image before: Xcode.app out of
#                               Apple's xip (runtime's `unxip`), and three tars from a Mac with that Xcode: its
#                               /Library/Developer with what Xcode's packages put in /Library/Apple, the iOS runtime's
#                               folder and Metal.xctoolchain (gzip or not). The old files stay in
#                               /root/xcode-before until `clean`; `xcode-back` puts them back
#   build-ci.sh assets <url>    a Mac VM's downloaded MobileAssets (/System/Library/AssetsV2: Vision's fast text
#                               recognition locks com.apple.linguisticdata there; an IPSW has none) from a tar at <url>
#                               (Nimbus' store, storage.get): on an xcode_27_2 VM, `sudo tar -cf ~/assetsv2.tar` of
#                               AssetsV2's entries but the two SIP keeps (DuetExpertCenterAsset, UAF_FM_Overrides)
#   build-ci.sh apksim          apksim (github.com/aglose/apksim, Apache-2.0: Android APKs headless in one JVM; isomer's
#                               Storybook jobs) built from source at APKSIM_COMMIT into /opt/apksim: their own build
#                               (gradle deps, scripts/build.sh) and their docker/Dockerfile through their
#                               scripts/docker-build.sh, with buildah behind a `docker` shim, TRAIN=0; /opt/apksim/apksim
#                               is a wrapper that sets apksim's own JRE (Temurin 24, /opt/apksim/jre), APKSIM_HOME and
#                               EGL_PLATFORM=surfaceless for apksim alone (Xvfb tests use EGL too)
#   build-ci.sh node            Node 22 (nodejs.org's linux-arm64 build, by SHA-256) at /opt/node-22, node, npm and npx
#                               on PATH: visor's web checks run on it, with nimbus-base's Chrome for Testing ($CHROME)
#   build-ci.sh pillow          Pillow (PyPI's wheel, by SHA-256) for the Mac's own python3, Xcode's 3.9, in
#                               /Library/Python/3.9/site-packages, where it looks by itself: proof scripts crop with it
#   build-ci.sh record <nimbus-base digest> [<tag>]   /root/README.txt and /etc/ci-image: what this image is made of;
#                               its first line names the image (the tag it will be saved as, e.g. local/ci:10) and
#                               juicebox's commit, so a job's log can say which image ran it
#   (by hand, while the nimbus-base pin predates Nimbus' #426: /usr/local/bin/android-start from AttilaTheFun/nimbus's
#   android-label branch, which no longer hangs when its output is piped; nimbus is private, so it is copied in, not
#   fetched here. ci:1 has android-label's 1d61fb1f793b, noted in /usr/local/share/android-start.origin)
#   build-ci.sh check           what the image must do: Linux Swift on PATH (Nimbus' runner tool needs it), Rosetta's
#                               libraries, gh/buildah/adb, isomer's job_tools.sh installing nothing, Waydroid and
#                               juicebox up at once
#   build-ci.sh clean           build trees, caches, logs and credentials out, before the save
#
# The next image from the one before it (local/ci:N-1), when only juicebox changed (as ci:21 and ci:22):
#   1. Lease local/ci:N-1 with the same parameters as above: `virtualization: true` gives the kernel with Android's binder,
#      without which `check` can't pass (ci:22's first build), cache: false.
#   2. Before anything boots: a copy of /root/.macos-prefix beside it, and a list of every file under
#      /usr/local/libexec/darling, /usr/local/bin and /root/juicebox with its mode, owner, extended attributes and SHA-256.
#   3. `juicebox <commit>`. It puts noble's glibc on both copies of mldr (usr/libexec/darling/mldr and bin/mldr), as
#      every install makes them anew without it; a mldr whose source didn't change must be the old image's, byte for byte.
#   4. The list again. Of the files that differ from the old image's, all but those meant to change may differ only by the
#      build's date, the commit's name, a UUID or a signature: compare the bytes, not the sizes.
#   5. The tests of what changed; then the copied prefix back, `record`, `check` (never stopped halfway: Waydroid stays
#      behind), Waydroid stopped, two boots (`juicebox-ci unlocked`, tools/appkit/screen-capture.swift), `clean`, the list
#      once more, and a search for credentials. Then the save.
set -euo pipefail
HERE=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/../.." && pwd)
# (this script is also run as a copy, from outside its checkout)
VIEW=$HERE/tools/ci/with-build-packages; [ -x "$VIEW" ] || VIEW=/root/juicebox/tools/ci/with-build-packages
say() { printf '\n==> %s\n' "$*"; }

# Debian packages added to what the image has, never in place of it: an image on a shared base must keep the base's own
# versions, or a build finds other libraries here than in the images beside it (plain installs moved libc6 and git in
# ci:1's build). apt says first what it would do; if that replaces or removes an installed package, nothing is done.
add_packages() {
	moves_nothing "$@" || return 1
	DEBIAN_FRONTEND=noninteractive apt-get install -y -q --no-upgrade --no-install-recommends "$@"
}

moves_nothing() {
	local plan moved
	plan=$(apt-get -s install --no-upgrade --no-install-recommends "$@") || { printf '%s\n' "$plan" | tail -n 20 >&2; return 1; }
	# ("Inst git [1:2.53.0-1] (1:2.53.0-2 Ubuntu:…)": the version it has in brackets, where it has one)
	moved=$(printf '%s\n' "$plan" | awk '$1 == "Remv" { print "  " $2 " " $3 " would be removed" }
		$1 == "Inst" && $3 ~ /^\[/ { print "  " $2 " " $3 " would become " substr($4, 2) }')
	if [ -n "$moved" ]; then
		printf 'build-ci.sh: this install would change what the image already has, so nothing was installed:\n%s\n' "$moved" >&2
		printf 'The package lists are newer than the base: install from the snapshot of the archive the base was made from.\n' >&2
		return 1
	fi
}

nodarwin() {
	# nimbus-base's darwin layer (agent-sim's Darling, its iOS simulator, the shims beside it) installs where juicebox's
	# Darling goes: out, before juicebox is installed. juicebox brings Darling, the simulator (Xcode's own simctl) and
	# macOS.
	say "nimbus-base's darwin layer out"
	rm -rf /usr/local/libexec/darling /root/x86sim   # (X86SIM_ROOT in the image's config names it: nothing reads it)
	rm -f /usr/local/bin/{agent-sim,darling,darlingserver,darling-coredump,darpath,launchctl,xcrun}
}

packages() {
	export DEBIAN_FRONTEND=noninteractive
	. /etc/os-release
	say "Rosetta's amd64 libraries (the Android NDK's and build-tools' x86_64 programs), for $UBUNTU_CODENAME"
	dpkg --add-architecture amd64
	# (the arm64 entries say so, and amd64 comes from Ubuntu's main archive: ports has no amd64)
	if [ -f /etc/apt/sources.list.d/ubuntu.sources ] && ! grep -q '^Architectures: arm64' /etc/apt/sources.list.d/ubuntu.sources; then
		sed -i 's/^Types: deb$/Types: deb\nArchitectures: arm64/' /etc/apt/sources.list.d/ubuntu.sources
	fi
	printf '%s\n' 'Types: deb' 'URIs: http://archive.ubuntu.com/ubuntu/' "Suites: $UBUNTU_CODENAME $UBUNTU_CODENAME-updates" \
		'Components: main' 'Architectures: amd64' 'Signed-By: /usr/share/keyrings/ubuntu-archive-keyring.gpg' '' \
		'Types: deb' 'URIs: http://security.ubuntu.com/ubuntu/' "Suites: $UBUNTU_CODENAME-security" 'Components: main' \
		'Architectures: amd64' 'Signed-By: /usr/share/keyrings/ubuntu-archive-keyring.gpg' > /etc/apt/sources.list.d/ubuntu-amd64.sources
	say "gh"
	install -d -m 755 /etc/apt/keyrings
	curl -fsSL https://cli.github.com/packages/githubcli-archive-keyring.gpg -o /etc/apt/keyrings/githubcli-archive-keyring.gpg
	echo "deb [arch=arm64 signed-by=/etc/apt/keyrings/githubcli-archive-keyring.gpg] https://cli.github.com/packages stable main" \
		> /etc/apt/sources.list.d/github-cli.list
	apt-get update -q
	# isomer's jobs (Isomer, 2026-12-12: what isomer-ci and its job_tools.sh add to nimbus-base's layers): the amd64
	# libraries, the Linux Storybook's build, the headful tests' X server, job_tools' small tools, gh, Pillow; Visor's
	# agent image: buildah
	say "Packages"
	add_packages \
		libc6:amd64 libstdc++6:amd64 zlib1g:amd64 \
		pkg-config lld libsdl2-dev libsdl2-ttf-dev libgl-dev libegl-dev libgles-dev libglvnd-dev libgtk-3-dev libwebkit2gtk-4.1-dev \
		xvfb zip openssl gzip gh python3-pil buildah patchelf zstd
	say "Rust (mtlvk is built with it)"
	command -v cargo > /dev/null || [ -x "$HOME/.cargo/bin/cargo" ] || \
		curl -fsSL https://sh.rustup.rs | sh -s -- -y -q --profile minimal
}

build_packages() {
	# What only juicebox's own builds need (Darling's and Mesa's headers and tools), beside /usr rather than in it: a
	# header or library in the CI image that an agent's container lacks makes the same build differ between the two.
	# tools/ci/with-build-packages runs a command that sees them. juicebox's jobs have no apt mirror in their egress
	# (2026-12-18), so everything they need is here.
	local B=/opt/build-packages
	local packages=(
		# Darling (build-darling.sh's list)
		ca-certificates git git-lfs curl xz-utils file python3 iproute2 cmake ninja-build automake autoconf bison flex
		pkg-config clang lld llvm-dev libc++-dev libfuse-dev libudev-dev libcairo2-dev libgl1-mesa-dev libglu1-mesa-dev
		libtiff5-dev libfreetype6-dev libelf-dev libxml2-dev libegl1-mesa-dev libfontconfig1-dev libbsd-dev libxrandr-dev
		libxcursor-dev libgif-dev libavutil-dev libpulse-dev libavformat-dev libavcodec-dev libswresample-dev libdbus-1-dev
		libxkbfile-dev libssl-dev libstdc++-12-dev libcap2-bin libvulkan-dev libxkbcommon-dev libcap-dev libbz2-dev
		zlib1g-dev libxi-dev libxext-dev libxfixes-dev libxrender-dev libxtst-dev python3-pil cpio unzip zstd
		# Mesa (lavapipe)
		meson python3-mako python3-yaml python3-ply glslang-tools libdrm-dev byacc llvm-22-dev libclang-cpp22-dev
		libx11-dev libx11-xcb-dev libxcb1-dev libxcb-dri3-dev libxcb-present-dev libxcb-randr0-dev libxcb-shm0-dev
		libxcb-xfixes0-dev libxshmfence-dev libxxf86vm-dev libwayland-dev wayland-protocols libwayland-egl-backend-dev
		libzstd-dev libexpat1-dev patchelf
	)
	say "What juicebox's own programs load when they run (in /usr: named among the exceptions)"
	apt-get update -q
	add_packages libllvm22 mesa-vulkan-drivers
	say "Packages for juicebox's own builds, in $B"
	moves_nothing "${packages[@]}"
	# (fetched first: the image's /etc/resolv.conf can be a mount of its own, which the view below doesn't have)
	DEBIAN_FRONTEND=noninteractive apt-get install -y -q -d --no-upgrade --no-install-recommends "${packages[@]}"
	rm -rf "$B" && mkdir -p "$B"/{usr,etc,dpkg,work/{usr,etc,dpkg},local}
	# apt and dpkg with what they write going into $B, over folders they see as the image has them
	unshare --mount --propagation private bash -euc '
		B=$1; shift
		over() { mount -t overlay overlay -o "lowerdir=$2,upperdir=$B/$1,workdir=$B/work/$1" "$2"; }
		over usr /usr; over etc /etc; over dpkg /var/lib/dpkg
		DEBIAN_FRONTEND=noninteractive apt-get install -y -q --no-download --no-upgrade --no-install-recommends "$@"
	' _ "$B" "${packages[@]}"
	comm -13 <(dpkg-query -W -f '${binary:Package} ${Version}\n' | sort) \
		<(dpkg-query --admindir="$B/dpkg" -W -f '${binary:Package} ${Version}\n' | sort) > "$B/packages.txt"
	# (of /etc only the choices between programs of one name, yacc's, are needed; dpkg's own state would go stale)
	mkdir -p "$B/alternatives"; [ ! -d "$B/etc/alternatives" ] || cp -a "$B/etc/alternatives/." "$B/alternatives/"
	rm -rf "$B/etc" "$B/dpkg" "$B/work"
	echo "$(wc -l < "$B/packages.txt") packages, $(du -sh "$B" | cut -f1)"
	"$VIEW" bash -c 'command -v cmake ninja meson byacc glslangValidator llvm-config-22'
	say "Mesa's source"
	install -d -m 755 /opt/src
	curl -fsSL -o /opt/src/mesa-26.2.4.tar.xz.part https://archive.mesa3d.org/mesa-26.2.4.tar.xz
	echo "bce5f7fbebb934373b86c999a064d52fb5065878dc57f287f95346648ec832e9  /opt/src/mesa-26.2.4.tar.xz.part" | sha256sum -c -
	mv /opt/src/mesa-26.2.4.tar.xz.part /opt/src/mesa-26.2.4.tar.xz
}

bazelrc() {
	# Bazel's settings for the whole image (Nimbus, 2026-12-23): its C compiler is gcc where CC isn't set, and nothing
	# in the image's own environment can be set here (a save keeps the environment of the image it came from).
	# (added to the base's own file, never in its place: the base may keep a cache space of its own there)
	grep -qx 'common --repo_env=CC=clang' /etc/bazel.bazelrc 2> /dev/null ||
		printf '%s\n' "# rules_swift refuses gcc, which Bazel picks when CC isn't set." 'common --repo_env=CC=clang' >> /etc/bazel.bazelrc
	# rules_apple compiles .plist resources with plutil from the action's PATH, which these repositories set to /bin and
	# /usr/bin; Swift's toolchain has the only one (images' release build on ci:14: "plutil: command not found")
	ln -sfn /opt/swift/usr/bin/plutil /usr/bin/plutil
}

juicebox() {
	bazelrc
	local ref=${1:-main}
	say "juicebox at $ref"
	[ -d /root/juicebox/.git ] || git clone -q https://github.com/AttilaTheFun/juicebox.git /root/juicebox
	git -C /root/juicebox fetch -q origin && git -C /root/juicebox checkout -q --detach "origin/$ref" 2>/dev/null || git -C /root/juicebox checkout -q --detach "$ref"
	git -C /root/juicebox log --oneline -1
	# (Ubuntu's own clang, not the one in Swift's toolchain, which nimbus-base puts first on PATH)
	PATH="/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin:$HOME/.cargo/bin" CC=/usr/bin/clang CXX=/usr/bin/clang++ \
		"$VIEW" bash /root/juicebox/install.sh > /root/install.log 2>&1 || { tail -30 /root/install.log; exit 1; }
	! grep -q "AssertionError" /root/install.log || { echo "install.sh reported errors: /root/install.log"; exit 1; }
	ln -sfn /root/juicebox/tools/ci/juicebox-ci /usr/local/bin/juicebox-ci
	# (an image that has noble's glibc already: the install made mldr anew)
	[ ! -d /opt/darling-glibc ] || mldr_glibc
	still_wallpaper
}

gatekeeper() {
	# Gatekeeper's service in a root from before 2026-12-28 (make-root.sh does both for a new one): its launchd job, which
	# was left out, Apple's own file from a Mac with this macOS (the argument), and the list of the system's own programs.
	local R=${CI_ROOT:-/root/macos2/root} job=System/Library/LaunchDaemons/com.apple.security.syspolicy.plist
	say "Gatekeeper's service"
	[ -f "$R/$job" ] || install -m 644 "${1:?the job of a Mac with this macOS: /$job}" "$R/$job"
	/opt/swift/usr/bin/swift run -c release --package-path /root/juicebox/runtime --scratch-path /root/runtime-build applejuice trust-list "$R" | tail -1
	# (what swift run leaves: its build, a file in the checkout, its own settings)
	rm -rf /root/runtime-build /root/juicebox/runtime/Package.resolved /root/.swiftpm
}

launch_list() {
	# The system's own list of its programs, and from where each may start, in a root from before 2026-12-31 (make-root.sh puts it
	# into a new one): the one small file out of Apple's restore image, of the macOS that the root has. Apple's, like the root.
	local R=${CI_ROOT:-/root/macos2/root} work build url
	work=$(mktemp -d)
	build=$(python3 -I -c 'import plistlib, sys; print(plistlib.load(open(sys.argv[1], "rb"))["ProductBuildVersion"])' "$R/System/Library/CoreServices/SystemVersion.plist")
	say "The list of the system's programs of macOS $build"
	[ "$build" = 26A434 ] || { echo "another macOS than the one this list is known for: give its SHA-256 here"; return 1; }
	curl -fsSL -o "$work/ipsw.tgz" https://github.com/blacktop/ipsw/releases/download/v3.1.752/ipsw_3.1.752_linux_arm64.tar.gz
	echo "306c20b31d7478b7154cd27209603fbd4fb0bab28025226fa946f66ac1a3376d  $work/ipsw.tgz" | sha256sum -c
	tar xzf "$work/ipsw.tgz" -C "$work" ipsw
	url=$("$work/ipsw" download ipsw --device Mac14,8 --build "$build" --urls | tail -1)
	"$work/ipsw" extract --remote "$url" --pattern 'trustcache$' --flat -o "$work/lists"
	find "$work/lists" -name '*.trustcache' -exec /opt/swift/usr/bin/swift run -c release --package-path /root/juicebox/runtime --scratch-path /root/runtime-build applejuice launch-list "$R" {} + | tail -1
	rm -rf "$work" /root/runtime-build /root/juicebox/runtime/Package.resolved /root/.swiftpm
	launch_list_is_there
}

launch_list_is_there() { echo "fb5dfc1af199e02e301812d015398b7277b9c2982f51ce171d014c94dd316490  ${CI_ROOT:-/root/macos2/root}/usr/standalone/firmware/system.trustcache" | sha256sum -c; }

# The logged-in user's wallpaper: the default's own still picture, not the default, a video, which here was decoded and
# drawn for as long as macOS was up (about one core of every job's). Apple's picture stays where it is; this only names it.
still_wallpaper() {
	local store="/root/.macos-prefix/Users/tester/Library/Application Support/com.apple.wallpaper/Store"
	[ -d "$store" ] || { say "no wallpaper choice yet (no user has logged in): the video stays"; return 0; }
	install -m 644 -o 501 -g 20 /root/juicebox/tools/image/still-wallpaper.plist "$store/Index.plist"
}

mesa() {
	# juicebox's lavapipe (mesa/README.md): Mesa 26.2.4 from /opt/src with mesa/lavapipe-like-metal.patch, at
	# /opt/juicebox-mesa. Only mtlvk uses it (boot.sh points its Vulkan loader there); the system's Vulkan is left as it
	# is for every other job. After `build_packages` (its build dependencies and source) and `juicebox` (the patch). CI's
	# verify runs it too, from its own checkout: the image's lavapipe is the last commit's.
	say "juicebox's lavapipe at /opt/juicebox-mesa"
	echo "bce5f7fbebb934373b86c999a064d52fb5065878dc57f287f95346648ec832e9  /opt/src/mesa-26.2.4.tar.xz" | sha256sum -c -
	local w=/root/mesa-build changes=$HERE/mesa/lavapipe-like-metal.patch; [ -f "$changes" ] || changes=/root/juicebox/mesa/lavapipe-like-metal.patch
	sha256sum "$changes"
	rm -rf "$w" && mkdir -p "$w" && tar -C "$w" -xf /opt/src/mesa-26.2.4.tar.xz
	(cd "$w/mesa-26.2.4" && patch -p1 -s < "$changes" &&
		printf "[binaries]\nllvm-config = '/usr/lib/llvm-22/bin/llvm-config'\n" > native.ini &&
		"$VIEW" meson setup build --native-file native.ini -Dprefix=/opt/juicebox-mesa -Dbuildtype=release -Dgallium-drivers= \
			-Dvulkan-drivers=swrast -Dplatforms=x11,wayland -Dglx=disabled -Degl=disabled -Dgbm=disabled -Dopengl=false \
			-Dgles1=disabled -Dgles2=disabled -Dllvm=enabled -Dshared-llvm=enabled -Dvideo-codecs= -Dvulkan-layers= -Dtools= \
			-Dbuild-tests=false > /root/mesa-build.log 2>&1 &&
		"$VIEW" ninja -C build -j "${JOBS:-8}" >> /root/mesa-build.log 2>&1 &&
		"$VIEW" ninja -C build install >> /root/mesa-build.log 2>&1) ||
		{ tail -30 /root/mesa-build.log; exit 1; }
	# (mtlvk's pipelines are kept by the device's name, which stays the same: none made with the lavapipe before)
	rm -rf "$w" /root/mesa-build.log /root/.cache/metal2vulkan-rt /root/.cache/mesa_shader_cache*
	ls /opt/juicebox-mesa/share/vulkan/icd.d/
}

apple() {
	say "Apple's root and the prefix: waiting on port 9000"
	python3 - <<'PY'
import socket, subprocess, sys
s = socket.socket(); s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1); s.bind(("0.0.0.0", 9000)); s.listen(1)
c, _ = s.accept()
p = subprocess.Popen(["tar", "-xpf", "-", "--numeric-owner", "--xattrs", "--xattrs-include=*", "--acls", "-C", "/root"], stdin=subprocess.PIPE)
n = 0
while True:
    b = c.recv(1 << 20)
    if not b: break
    p.stdin.write(b); n += len(b)
p.stdin.close(); rc = p.wait()
print(f"received {n} bytes; tar {rc}", flush=True)
sys.exit(rc)
PY
	du -sh /root/macos2 /root/.macos-prefix
}

android() {
	# Waydroid's Android with its cgroups writable (Nimbus' #436, 2026-12-12: Waydroid's LXC configuration mounts them
	# read-only, `cgroup:ro`, so no app's process group could be made and an isolated process, WebView's sandboxed
	# renderer, never started). On a nimbus-base from before #436: its config_base, and a configuration `waydroid init`
	# already wrote (an image whose Waydroid was started once before it was saved). Nothing to do on a later base.
	say "Waydroid's cgroups read-write"
	local f
	for f in /usr/lib/waydroid/data/configs/config_base /var/lib/waydroid/lxc/waydroid/config; do
		[ -f "$f" ] || continue
		sed -i 's/^lxc.mount.auto = cgroup:ro /lxc.mount.auto = cgroup:rw /' "$f"
		! grep -q '^lxc.mount.auto = cgroup:ro ' "$f" && echo "$f: cgroup:rw"
	done
}

mldr_glibc() {
	# both copies: each installs without it, and ci:22's build nearly shipped one that way
	local m
	for m in /usr/local/libexec/darling/usr/libexec/darling/mldr /usr/local/libexec/darling/bin/mldr; do
		patchelf --set-interpreter /opt/darling-glibc/ld-linux-aarch64.so.1 --set-rpath /opt/darling-glibc "$m"
		ldd "$m" | grep darling-glibc
	done
}

glibc() {
	# mldr, the program every Darwin process runs in, on the glibc juicebox is built and tested with (Ubuntu noble's
	# 2.39), not the image's: glibc 2.43 (Ubuntu 26.04) put its thread stacks' guard inside the stack's mapping and Apple's
	# programs crashed or hung at random under it (simctl segfaulted; launchd's agent died). The three files come from a
	# juicebox lease (noble) on port 9001: there, `cd /usr/lib/aarch64-linux-gnu && tar -chf - ld-linux-aarch64.so.1
	# libc.so.6 libm.so.6 > /dev/tcp/<this lease's address>/9001`.
	say "noble's glibc for mldr: waiting on port 9001"
	mkdir -p /opt/darling-glibc
	python3 - <<'PY'
import socket, subprocess, sys
s = socket.socket(); s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1); s.bind(("0.0.0.0", 9001)); s.listen(1)
c, _ = s.accept()
p = subprocess.Popen(["tar", "-xpf", "-", "-C", "/opt/darling-glibc"], stdin=subprocess.PIPE)
while True:
    b = c.recv(1 << 20)
    if not b: break
    p.stdin.write(b)
p.stdin.close(); sys.exit(p.wait())
PY
	mldr_glibc
	/opt/darling-glibc/libc.so.6 2>/dev/null | head -1 || true
}

xcode() {
	local app=${1:?xcode <Xcode.app> <developer.tar> <runtime.tar> <metal.tar>} developer=${2:?} runtime=${3:?} metal=${4:?}
	local R=${CI_ROOT:-/root/macos2/root} P=${CI_PREFIX:-/root/.macos-prefix} B=${CI_BEFORE:-/root/xcode-before} N=${CI_NEW:-/root/xcode-new} f
	say "Xcode $(xcode_version "$app") in the place of $(xcode_version "$R/Applications/Xcode.app")"
	[ ! -e "$B" ] || { echo "$B is there already: xcode-back or clean first"; exit 1; }
	juicebox-ci down > /dev/null 2>&1 || true
	# everything unpacked and looked at beside the old files, so that a bad tar changes nothing
	rm -rf "$N"; mkdir -p "$N/runtime" "$N/metal"
	# (GNU tar warns about Apple's extended headers, which it skips; what it can't write is an error)
	tar -xpf "$developer" --numeric-owner --warning=no-unknown-keyword -C "$N"
	tar -xpf "$runtime" --numeric-owner --warning=no-unknown-keyword -C "$N/runtime"
	tar -xpf "$metal" --numeric-owner --warning=no-unknown-keyword -C "$N/metal"
	[ -d "$N/Library/Developer/PrivateFrameworks/CoreSimulator.framework" ] || { echo "no CoreSimulator in $developer"; exit 1; }
	[ "$(ls "$N/runtime" | grep -c '\.simruntime$')" = 1 ] && [ "$(ls "$N/runtime" | wc -l)" = 1 ] || { echo "$runtime must hold one .simruntime"; exit 1; }
	[ -x "$N/metal/Metal.xctoolchain/usr/bin/metal" ] || { echo "no Metal.xctoolchain in $metal"; exit 1; }
	mkdir -p "$N/Library/Developer/CoreSimulator/Profiles/Runtimes" "$N/Library/Developer/Toolchains"
	mv "$N"/runtime/*.simruntime "$N/Library/Developer/CoreSimulator/Profiles/Runtimes/"
	mv "$N/metal/Metal.xctoolchain" "$N/Library/Developer/Toolchains/"
	# (27.3 finds no runtime where these are another's or open to others: Apple's release notes)
	for f in Library/Developer Library/Developer/CoreSimulator Library/Developer/CoreSimulator/Profiles Library/Developer/CoreSimulator/Profiles/Runtimes; do
		chown 0:0 "$N/$f"; chmod 755 "$N/$f"
	done
	python3 "$HERE/bake-sim-cache.py" "$N"/Library/Developer/CoreSimulator/Profiles/Runtimes/*.simruntime/Contents/Resources/RuntimeRoot/System/Library/Caches/com.apple.dyld/dyld_sim_shared_cache_arm64*
	mkdir -p "$B/root/Applications" "$B/root/Library" "$B/prefix"
	mv "$R/Applications/Xcode.app" "$B/root/Applications/"
	mv "$R/Library/Developer" "$B/root/Library/"
	mv "$app" "$R/Applications/Xcode.app"
	mv "$N/Library/Developer" "$R/Library/Developer"
	# (over what's there: the rest of /Library/Apple is macOS' own)
	if [ -d "$N/Library/Apple" ]; then cp -a "$R/Library/Apple" "$B/root/Library/"; cp -a --remove-destination "$N/Library/Apple/." "$R/Library/Apple/"; fi
	rm -rf "$N"
	# The prefix's own copies hide the root's, and what the old Xcode left there is the old one's: its licence, its
	# simulators, its caches. (A boot then accepts the licence and makes the simulators again.)
	for f in Applications/Xcode.app Library/Developer Library/Preferences/com.apple.dt.Xcode.plist Users/tester/Library/Developer \
		Users/tester/Library/Caches/com.apple.dt.Xcode Users/tester/Library/Preferences/com.apple.CoreSimulator.plist; do
		[ -e "$P/$f" ] || continue
		mkdir -p "$B/prefix/$(dirname "$f")"; mv "$P/$f" "$B/prefix/$f"
	done
	say "in place: Xcode $(xcode_version "$R/Applications/Xcode.app"), $(ls "$R/Library/Developer/CoreSimulator/Profiles/Runtimes")"
}

plist_value() { python3 -I -c 'import plistlib, sys; print(plistlib.load(open(sys.argv[1], "rb"))[sys.argv[2]])' "$1" "$2"; }
xcode_version() { python3 -I -c 'import plistlib, sys; p = plistlib.load(open(sys.argv[1] + "/Contents/version.plist", "rb")); print(p["CFBundleShortVersionString"], "(" + p["ProductBuildVersion"] + ")")' "$1"; }

xcode-back() {
	local R=${CI_ROOT:-/root/macos2/root} P=${CI_PREFIX:-/root/.macos-prefix} B=${CI_BEFORE:-/root/xcode-before} f
	[ -d "$B/root/Applications/Xcode.app" ] && [ -d "$B/root/Library/Developer" ] || { echo "no Xcode in $B"; exit 1; }
	juicebox-ci down > /dev/null 2>&1 || true
	rm -rf "$R/Applications/Xcode.app" "$R/Library/Developer"
	mv "$B/root/Applications/Xcode.app" "$R/Applications/"; mv "$B/root/Library/Developer" "$R/Library/"
	if [ -d "$B/root/Library/Apple" ]; then rm -rf "$R/Library/Apple"; mv "$B/root/Library/Apple" "$R/Library/"; fi
	for f in Applications/Xcode.app Library/Developer Library/Preferences/com.apple.dt.Xcode.plist Users/tester/Library/Developer \
		Users/tester/Library/Caches/com.apple.dt.Xcode Users/tester/Library/Preferences/com.apple.CoreSimulator.plist; do
		rm -rf "${P:?}/$f"
		[ ! -e "$B/prefix/$f" ] || { mkdir -p "$P/$(dirname "$f")"; mv "$B/prefix/$f" "$P/$f"; }
	done
	rm -rf "$B"
	say "back: Xcode $(xcode_version "$R/Applications/Xcode.app")"
}

assets() {
	local url=$1 root=/root/macos2/root
	say "a Mac VM's MobileAssets into Apple's root"
	juicebox-ci down > /dev/null 2>&1 || true
	curl -fsS -o /root/assetsv2.tar "$url"
	sha256sum /root/assetsv2.tar | cut -d' ' -f1 > /etc/ci-image-assets
	# (GNU tar warns about Apple's xattrs and flags, which it skips, and about the IPSW's own preinstalled assets,
	# which it keeps: neither stops it)
	tar -xpf /root/assetsv2.tar --numeric-owner -C "$root/System/Library" 2> /dev/null || true
	rm -f /root/assetsv2.tar
	[ -L "$root/System/Library/AssetsV2/locks/com.apple.UnifiedAssetFramework/com.apple.linguisticdata/shared_locks/atomic_instance_latest.locker" ]
	# The prefix's own AssetsV2, made by boots before the assets were there, is an upper directory that hides the
	# root's (the lock directories were not found: NoSharedLock, errno 2). Out, so the root's shows through.
	rm -rf /root/.macos-prefix/System/Library/AssetsV2
	du -sh "$root/System/Library/AssetsV2"
}

# apksim, pinned: their commit (tag v0.101.0), and the build's tools by SHA-256 (Gradle as their linux-build action
# uses, Temurin 17 for Gradle and 24 for the runtime; Temurin 24's JRE is apksim's own Java at /opt/apksim/jre)
APKSIM_COMMIT=ecef6887e70aec5956236e31c6fa78b61a5208f5
APKSIM_VERSION=0.101.0
APKSIM_GRADLE=(https://services.gradle.org/distributions/gradle-8.14.2-bin.zip 7197a12f450794931532469d4ff21a59ea2c1cd59a3ec3f89c035c3c420a6999)
APKSIM_JDK17=(https://github.com/adoptium/temurin17-binaries/releases/download/jdk-17.0.21.1%2B2/OpenJDK17U-jdk_aarch64_linux_hotspot_17.0.21.1_2.tar.gz 1d808f4b558e9de63d8ba3ead21ffc8b9de204894eff3c19d52c1480aa17cc58)
APKSIM_JDK24=(https://github.com/adoptium/temurin24-binaries/releases/download/jdk-24.0.2%2B12/OpenJDK24U-jdk_aarch64_linux_hotspot_24.0.2_12.tar.gz 6f8725d186d05c627176db9c46c732a6ef3ba41d9e9b3775c4727fc8ac642bb2)
APKSIM_JRE24=(https://github.com/adoptium/temurin24-binaries/releases/download/jdk-24.0.2%2B12/OpenJDK24U-jre_aarch64_linux_hotspot_24.0.2_12.tar.gz 6b06ed1d91930ef86afc7d2159948aa9b3054b154cd8afda35d1fddd158fc11d)

apksim() {
	local B=/var/tmp/apksim-build
	fetch() { curl -fsSL -o "$3" "$1" && echo "$2  $3" | sha256sum -c - > /dev/null; }
	unpack() { mkdir -p "$2" && tar -xzf "$1" -C "$2" --strip-components=1; }
	rm -rf "$B" && mkdir -p "$B/tools"
	say "apksim's build tools: Gradle 8.14.2, Temurin 17 and 24 (SHA-256 checked)"
	fetch "${APKSIM_GRADLE[@]}" "$B/gradle.zip" && (cd "$B/tools" && unzip -q ../gradle.zip)
	fetch "${APKSIM_JDK17[@]}" "$B/jdk17.tgz" && unpack "$B/jdk17.tgz" "$B/tools/jdk17"
	fetch "${APKSIM_JDK24[@]}" "$B/jdk24.tgz" && unpack "$B/jdk24.tgz" "$B/tools/jdk24"
	fetch "${APKSIM_JRE24[@]}" "$B/jre24.tgz"
	say "apksim at $APKSIM_COMMIT (v$APKSIM_VERSION)"
	git init -q "$B/src" && git -C "$B/src" fetch -q --depth 1 https://github.com/aglose/apksim.git "$APKSIM_COMMIT"
	git -C "$B/src" checkout -q FETCH_HEAD
	cd "$B/src"
	# (their linux-build action: the runtime's libraries with JDK 17's Gradle, the .aar's classes unpacked; the runtime
	# compiled with JDK 24)
	# (Gradle's own files under the build folder, which goes at the end: none left in /root/.gradle)
	export GRADLE_USER_HOME="$B/gradle-home"
	JAVA_HOME="$B/tools/jdk17" PATH="$B/tools/jdk17/bin:$B/tools/gradle-8.14.2/bin:$PATH" gradle -q deps --console=plain
	for a in work/lib/*.aar; do unzip -p "$a" classes.jar > "${a%.aar}.jar"; done
	JAVA_HOME="$B/tools/jdk24" PATH="$B/tools/jdk24/bin:$PATH" scripts/build.sh
	# (no test app on arm64: Google's aapt2 is x86_64 only; with TRAIN=0 the image's train.apk is never read, but
	# docker-build.sh copies it into the context and the Dockerfile binds it)
	mkdir -p testapks/composeapp/app/build/outputs/apk/debug && : > testapks/composeapp/app/build/outputs/apk/debug/app-debug.apk
	say "their docker/Dockerfile through their scripts/docker-build.sh, with buildah"
	# (buildah makes its build containers through netavark even with --network host; nimbus-base's buildah has none)
	command -v netavark > /dev/null || [ -x /usr/lib/podman/netavark ] || \
		add_packages netavark
	# (a `docker` for docker-build.sh: `buildx version` answers, `buildx build` is buildah's bud without --load and
	# --allow, which only docker has)
	mkdir -p "$B/shim" && cat > "$B/shim/docker" <<'SHIM'
#!/bin/bash
[ "$1 $2" = "buildx version" ] && exit 0
[ "$1 $2" = "buildx inspect" ] && exit 1
[ "$1 $2" = "buildx build" ] || { echo "docker shim: $*: not supported" >&2; exit 1; }
shift 2; args=()
while [ $# -gt 0 ]; do case "$1" in --load) ;; --allow) shift ;; *) args+=("$1") ;; esac; shift; done
export CONTAINERS_REGISTRIES_CONF=${CONTAINERS_REGISTRIES_CONF:-/var/tmp/apksim-build/registries.conf}
exec buildah bud --layers --isolation chroot --storage-driver vfs "${args[@]}"
SHIM
	# (the Dockerfile names Docker Hub's images short, eclipse-temurin:24-jdk; for this build only, they mean Docker Hub)
	printf 'unqualified-search-registries = ["docker.io"]\nshort-name-mode = "permissive"\n' > "$B/registries.conf"
	chmod +x "$B/shim/docker"
	PATH="$B/shim:$PATH" scripts/docker-build.sh localhost/apksim-ci --platform linux/arm64 --network host \
		--build-arg TRAIN=0 --build-arg VERSION="$APKSIM_VERSION" --build-arg ENABLE_X264=0
	say "/opt/apksim from the image; its own JRE; the wrapper; the runtime's libraries"
	local ctr mnt
	export CONTAINERS_REGISTRIES_CONF="$B/registries.conf"
	ctr=$(buildah --storage-driver vfs from localhost/apksim-ci) && mnt=$(buildah --storage-driver vfs mount "$ctr")
	rm -rf /opt/apksim && cp -a "$mnt/opt/apksim" /opt/apksim
	buildah --storage-driver vfs umount "$ctr" > /dev/null && buildah --storage-driver vfs rm "$ctr" > /dev/null
	buildah --storage-driver vfs rmi -a -f > /dev/null 2>&1 || true
	unpack "$B/jre24.tgz" /opt/apksim/jre
	mv /opt/apksim/apksim /opt/apksim/apksim-launcher
	cat > /opt/apksim/apksim <<'WRAP'
#!/bin/bash
# apksim with its own JRE and state folder, and Mesa's EGL on its surfaceless platform for it alone (juicebox's
# build-ci.sh apksim; their launcher is apksim-launcher beside this)
export APKSIM_JAVA=/opt/apksim/jre/bin/java APKSIM_HOME=/opt/apksim/work EGL_PLATFORM=surfaceless
exec /opt/apksim/apksim-launcher "$@"
WRAP
	chmod 755 /opt/apksim/apksim
	# (any CI user writes apksim's state: its startup and class caches)
	chmod -R a+rwX /opt/apksim/work
	# (the runtime's libraries, as their image's final stage installs them, by this Ubuntu's names: 26.04 has OpenH264 8,
	# which apksim opens, and libvpx 12, which it doesn't yet (it knows 7 to 9): apksim serve's VP9 stream isn't
	# there, its H.264 stream and everything else is)
	export DEBIAN_FRONTEND=noninteractive
	apt-get update -q
	local h264=libopenh264-7 vpx=libvpx9
	apt-cache show libopenh264-7 > /dev/null 2>&1 || h264=libopenh264-8
	apt-cache show libvpx9 > /dev/null 2>&1 || vpx=libvpx12
	add_packages libegl1 libgles2 libegl-mesa0 libgl1-mesa-dri "$h264" "$vpx" libopus0
	printf 'apksim %s (github.com/aglose/apksim %s, Apache-2.0; LICENSE, NOTICE, THIRD-PARTY-NOTICES.md in /opt/apksim), built from source; FFmpeg 7.1.5 by SHA-256, LGPL-2.1+ (no --enable-gpl or --enable-nonfree; ENABLE_X264=0); Temurin 24.0.2 JRE; no VP9 stream (libvpx 12)\n' \
		"$APKSIM_VERSION" "$APKSIM_COMMIT" > /etc/ci-image-apksim
	cd / && rm -rf "$B" /root/.gradle /var/lib/containers/storage
	unset GRADLE_USER_HOME
	/opt/apksim/apksim --version
}

# Node, pinned (nodejs.org's SHASUMS256.txt): for visor's web checks, which spawn the image's Chrome ($CHROME) themselves
NODE=(https://nodejs.org/dist/v22.24.0/node-v22.24.0-linux-arm64.tar.xz 2c80687029b236cb3db838be270e061391b6cee0bf32ac9aa303a3f15c405152)

node() {
	say "Node 22 at /opt/node-22 (SHA-256 checked)"
	local t=/var/tmp/node.tar.xz
	curl -fsSL -o "$t" "${NODE[0]}" && echo "${NODE[1]}  $t" | sha256sum -c - > /dev/null
	rm -rf /opt/node-22 && mkdir -p /opt/node-22 && tar -xJf "$t" -C /opt/node-22 --strip-components=1 && rm -f "$t"
	for b in node npm npx; do ln -sf /opt/node-22/bin/$b /usr/local/bin/$b; done
	printf 'node %s (nodejs.org linux-arm64, SHA-256 %s)\n' "$(/opt/node-22/bin/node --version)" "${NODE[1]}" > /etc/ci-image-node
	/usr/local/bin/node --version
}

# The last Pillow with a wheel for Python 3.9, Xcode's (an Xcode with another Python needs another wheel; check says so)
PILLOW=(https://files.pythonhosted.org/packages/b5/a9/5749930caf674695867eb56a581e78eb5f524b7583ff10b01b6e5048acb3/pillow-11.3.0-cp39-cp39-macosx_11_0_arm64.whl 7aee118e30a4cf54fdd873bd3a29de51e29105ab11f9aad8c32123f58c8f8081)

pillow() {
	say "Pillow for the Mac's python3 (SHA-256 checked)"
	local t=/var/tmp/pillow.whl to=${CI_ROOT:-/root/macos2/root}/Library/Python/3.9/site-packages
	curl -fsSL -o "$t" "${PILLOW[0]}" && echo "${PILLOW[1]}  $t" | sha256sum -c - > /dev/null
	mkdir -p "$to" && rm -rf "$to"/PIL "$to"/pillow-*.dist-info && unzip -q "$t" -d "$to" && rm -f "$t"
	chmod -R go+rX "${to%/3.9/*}"
	ls "$to"
}

record() {
	local base=${1:?record <nimbus-base digest> [<tag>]} tag=${2:-local/ci (tag not given to record)}
	local jb; jb=$(git -C /root/juicebox rev-parse HEAD)
	printf '%s juicebox %s\nnimbus-base %s\njuicebox %s\nbuilt %s\n' "$tag" "$jb" "$base" "$jb" "$(date -u +%FT%TZ)" > /etc/ci-image
	# (the disk it was built on: the largest a CI label may ask for, since its ext4 can't grow much past it)
	printf 'disk %s\n' "$(df -BG --output=size / | tail -1 | tr -d ' ')" >> /etc/ci-image
	# (the MobileAssets' tar, when the assets stage ran)
	[ -f /etc/ci-image-assets ] && printf 'assetsv2 %s\n' "$(cat /etc/ci-image-assets)" >> /etc/ci-image
	# (apksim, when its stage ran: what it is, its licences)
	[ -f /etc/ci-image-apksim ] && cat /etc/ci-image-apksim >> /etc/ci-image
	[ -f /etc/ci-image-node ] && cat /etc/ci-image-node >> /etc/ci-image
	cat > /root/README.txt <<TXT
Nimbus' CI image (local/ci): nimbus-base ($base, public: Nimbus' tools/images/nimbus-base) with isomer's packages, gh,
buildah and Rust, and
juicebox at $jb (AttilaTheFun/juicebox: Apple's macOS $(plist_value /root/macos2/root/System/Library/CoreServices/SystemVersion.plist ProductVersion) userland on Darling; Xcode
$(xcode_version /root/macos2/root/Applications/Xcode.app), $(ls /root/macos2/root/Library/Developer/CoreSimulator/Profiles/Runtimes)), built by juicebox's tools/image/build-ci.sh. /etc/ci-image says the same.
PRIVATE: it contains Apple's software and is not to be redistributed (no public registry, no public assets, nothing
outside Nimbus' store).

  macOS and iOS steps:  juicebox-ci up; juicebox-ci run -- <command>    (tools/ci/juicebox-ci; README.md)
  Android:              Waydroid: android-start 1080x2400 420 (nimbus-base's), with the size's virtualization
  /root/juicebox        the checkout;  /root/macos2/root  Apple's root;  /root/.macos-prefix  its writable layer
  clang:                Swift's toolchain comes first on PATH (nimbus-base's order), so clang, clang-21, lld and the llvm-
                        tools by name are Swift's. Ubuntu's are /usr/bin/clang and so on: name them by path where it matters
  Android APKs headless: /opt/apksim/apksim (apksim, Apache-2.0, built from source; /opt/apksim/THIRD-PARTY-NOTICES.md)
TXT
	cat /etc/ci-image
}

clean() {
	say "Out: build trees, caches, logs, credentials"
	juicebox-ci down > /dev/null 2>&1 || true
	local T=/root/.macos-prefix/Users/tester
	rm -rf /root/xcode-before /root/xcode-new
	rm -rf /root/darling-juicebox /root/juicebox/mtlvk/target/release/{build,deps,incremental,.fingerprint} \
		/root/.cargo/registry /root/.cargo/git /var/tmp/juicebox-ci /root/install.log \
		"$T/visor" "$T/Library/Caches/bazel" "$T/Library/Caches/org.swift.swiftpm" "$T/.cache" "$T/Library/Developer/Xcode/DerivedData"
	# (every cache but the ones check's boot warmed: mtlvk's lowered pipelines and Mesa's compiled shaders, which a CI
	# job's first boot then finds)
	[ ! -d /root/.cache ] || find /root/.cache -mindepth 1 -maxdepth 1 ! -name metal2vulkan-rt ! -name 'mesa_shader_cache*' -exec rm -rf {} +
	rm -f "$T/.netrc" "$T/.bazelrc" /root/.bash_history "$T/.bash_history" "$T/.zsh_history"
	# (the file IDs of what the build saw: a boot starts its own table; the first name is ci:18's and before)
	rm -f /root/.macos-prefix/private/var/db/x86sim-fileids /root/.macos-prefix/private/var/db/x86sim-fileids-2
	# (root's, from a simulator that ran as root while the image was made. A Mac has no /var/mobile: a simulator's dasd
	# finds a database there that it can't use, and writes 22,000 log entries about it as the simulator starts)
	rm -rf /root/.macos-prefix/private/var/mobile
	# (no container starts with something in the keychain that goes by a program's signature. boot.sh sees to it at every
	# start; the image has none of its databases to begin with)
	(DPREFIX=/root/.macos-prefix PREPARED=
	. /root/juicebox/tools/harness/layers.sh
	signature_keychains | while read -r f; do prefix_remove "$f"; done
	[ -z "$(signature_keychains)" ])
	# (what macOS programs that crashed while the image was made left behind: ci:21 has 31, up to 296 MB each)
	find /root/.macos-prefix -xdev -name core -type f -delete
	rm -f /root/.android/adb.5037
	rm -rf /root/.ssh /root/.git-credentials /root/.config/gh
	# (Gradle's daemon registry: check's run of isomer's job tools makes one in /root/.gradle; ci:12 had it)
	rm -rf /root/.gradle
	# (what the verify action's tests leave in the checkout and beside it, where they ran on the machine that is saved)
	git -C /root/juicebox clean -fdxq runtime; rm -rf /root/.swiftpm
	pkill -x disk-images || true
	apt-get clean
	# (macOS is down, so nothing uses them; the folders themselves keep their modes)
	find /tmp /var/tmp -xdev -mindepth 1 -delete || true
	df -h / | tail -1
}

bazel_clang() {
	local w=/tmp/bazel-clang; rm -rf "$w" "$w.out"; mkdir -p "$w"
	printf 'module(name = "c")\nbazel_dep(name = "rules_cc", version = "0.2.14")\n' > "$w/MODULE.bazel"
	printf 'load("@rules_cc//cc:cc_library.bzl", "cc_library")\ncc_library(name = "c", srcs = ["c.c"])\n' > "$w/BUILD.bazel"
	echo 'int c(void) { return 0; }' > "$w/c.c"
	(cd "$w" && unset CC && bazel --output_user_root="$w.out" build //:c &&
		grep -h 'compiler = "clang"' "$(bazel --output_user_root="$w.out" info output_base)"/external/*local_config_cc/BUILD
		local r=$?; bazel --output_user_root="$w.out" shutdown; exit $r)
	chmod -R u+w "$w.out"; rm -rf "$w" "$w.out"
}

check() {
	# What the image must do before it is saved; any failure stops here.
	say "Linux Swift on PATH (Nimbus builds the runner's own tool, /opt/nimbus/bin, with it: without it a runner never connects)"
	command -v swift && swift --version
	say "Rosetta's x86_64 libraries"
	ls /lib/x86_64-linux-gnu/libc.so.6 /lib/x86_64-linux-gnu/libstdc++.so.6
	say "gh, buildah, adb, Chrome"
	gh --version | head -1; buildah --version; command -v adb android-start
	say "Mesa's build (juicebox's release job): its tools, LLVM 22 and its source"
	"$VIEW" bash -euc 'meson --version; llvm-config-22 --version; glslangValidator --version | head -1
		command -v cmake ninja byacc flex bison patchelf zstd; python3 -c "import mako, yaml, ply"'
	echo "bce5f7fbebb934373b86c999a064d52fb5065878dc57f287f95346648ec832e9  /opt/src/mesa-26.2.4.tar.xz" | sha256sum -c -
	say "juicebox's lavapipe, which mtlvk's boots use"
	ls /opt/juicebox-mesa/share/vulkan/icd.d/lvp_icd.*.json
	say "debugfs (nimbus-base's e2fsprogs), which isomer's release job reads Android's system images with"
	debugfs -V
	say "Windows under Wine, as isomer's Windows jobs run it (nimbus-base's windows layer)"
	# (Wine Staging 11.23 for arm64, for its AF_UNIX sockets, which SwiftNIO's event loop needs; Xvfb; Mesa's lavapipe,
	# which Wine's Direct3D reaches through vkd3d and wined3d; ImageMagick and window-shot for the pictures; DejaVu and
	# Liberation for fonts. Microsoft's half of the Windows toolchain is never in the image: a job fetches it by
	# SHA-256 from Nimbus' store.)
	wine --version | grep -x "wine-11.23 (Staging)"
	command -v Xvfb convert window-shot
	ls /usr/share/vulkan/icd.d/lvp_icd.json
	dpkg -s fonts-dejavu-core fonts-liberation > /dev/null
	rm -rf /tmp/wine-check
	Xvfb :91 -screen 0 1280x800x24 > /dev/null 2>&1 &
	local xvfb=$!
	WINEPREFIX=/tmp/wine-check timeout 180 wineboot -i > /dev/null 2>&1
	DISPLAY=:91 WINEPREFIX=/tmp/wine-check timeout 60 wine cmd /c "echo wine runs" | tr -d '\r' | grep -x "wine runs"
	WINEPREFIX=/tmp/wine-check wineserver -k || true
	kill $xvfb; rm -rf /tmp/wine-check
	say "apksim: its version, as a CI job runs it (no environment of its own)"
	env -i PATH=/usr/bin:/bin HOME=/tmp /opt/apksim/apksim --version | grep -x "apksim $APKSIM_VERSION"
	say "Node 22 on PATH, and nimbus-base's Chrome as \$CHROME (visor's web checks)"
	env -i PATH=/usr/local/bin:/usr/bin:/bin node --version | grep -E '^v22\.'
	[ -x "${CHROME:-/opt/chrome/chrome}" ] && "${CHROME:-/opt/chrome/chrome}" --version
	say "Bazel's C compiler is clang, with nothing set by the repository or the job"
	bazel_clang
	say "Gatekeeper's service, and the list of the system's own programs (applehost says yes to every program without it)"
	local root=${CI_ROOT:-/root/macos2/root}
	[ -f "$root/System/Library/LaunchDaemons/com.apple.security.syspolicy.plist" ]
	[ "$(stat -c %s "$root/private/var/db/applehost-trusted")" -ge 200000 ] # (20 bytes each: 14,377 in 27.0.1)
	launch_list_is_there
	say "applehost is built from this image's own juicebox and Darling, with nothing changed beside them"
	local applehost=/usr/local/libexec/darling/usr/libexec/darling/applehost jb pin
	jb=$(git -C /root/juicebox rev-parse HEAD); pin=$(sed -n 's/^DARLING_PIN=\([0-9a-f]*\).*/\1/p' /root/juicebox/build-darling.sh)
	grep -aoE 'applehost built from juicebox [0-9a-z-]+, Darling [0-9a-z]+' "$applehost"
	grep -aqF "applehost built from juicebox $jb, Darling $pin" "$applehost"
	say "plutil, with the PATH that rules_apple's actions have"
	echo '{"a": 1}' > /tmp/plutil-check.json
	[ "$(env -i PATH=/bin:/usr/bin plutil -convert binary1 -o - /tmp/plutil-check.json | head -c 6)" = bplist ]
	rm -f /tmp/plutil-check.json
	say "isomer's job tools install nothing (ISOMER_PLATFORMS=linux android web)"
	rm -rf /tmp/isomer-check && git clone -q --depth 1 https://github.com/AttilaTheFun/isomer.git /tmp/isomer-check
	(cd /tmp/isomer-check && ISOMER_PLATFORMS="linux android web" bash tools/ci/job_tools.sh)
	rm -rf /tmp/isomer-check
	say "Waydroid and juicebox at once"
	# (Android waits three minutes in vain on the plain kernel)
	zcat /proc/config.gz | grep -q '^CONFIG_ANDROID_BINDER_IPC=y' || { echo "no binder: lease this machine with virtualization"; exit 1; }
	android-start 1080x2400 420 > /tmp/android-start.log 2>&1 &
	export BOOT_START=$(date +%s) MTLVK_LIKE_A_MAC=1
	juicebox-ci up 600
	juicebox-ci run -- sw_vers
	# (a login within 45 s with like-a-mac on, juicebox CI's boot check; the boot also warms the caches clean keeps)
	sleep 45
	juicebox-ci run -e BOOT_START -- /bin/bash -c 'log show --start "$(date -j -f %s "$BOOT_START" "+%Y-%m-%d %H:%M:%S")" --predicate "eventMessage CONTAINS \"oot windows\"" | grep "No boot windows available"'
	# (and what a job draws first: the desktop with its wallpaper, blurs and shadows. ci:18's caches held only what the
	# login draws, 18 MB against ci:16's 31, and a job's first picture of the desktop took 31 s instead of 22)
	juicebox-ci run --timeout 240 -- /bin/bash -c 'until screencapture -x /tmp/warm.png && [ $(stat -f %z /tmp/warm.png) -gt 2000000 ]; do sleep 1; done; rm /tmp/warm.png'
	(cd /root/juicebox && juicebox-ci run --timeout 120 -- tools/calls/launch-list.sh)
	(cd /root/juicebox && juicebox-ci run --timeout 240 -- /bin/bash -c 'xcrun swiftc -O -o /tmp/window-shadows tools/appkit/window-shadows.swift && /tmp/window-shadows; r=$?; rm -f /tmp/window-shadows; exit $r')
	# (the session unlocked and the screen as it is, by now a minute into the boot: ci:18 was saved locked)
	(cd /root/juicebox && juicebox-ci run --timeout 240 -- /bin/bash -c 'xcrun swiftc -O -o /tmp/screen-capture tools/appkit/screen-capture.swift && /tmp/screen-capture; r=$?; rm -f /tmp/screen-capture; exit $r')
	for i in $(seq 1 60); do grep -q "android: ready" /tmp/android-start.log && break; sleep 5; done
	grep "android: ready" /tmp/android-start.log
	[ "$(adb devices | grep -cw device)" = 1 ]
	juicebox-ci run -- xcrun simctl list runtimes
	juicebox-ci run --timeout 60 -- python3 -c 'from PIL import Image; Image.new("RGB", (2, 2)).save("/tmp/pillow.png"); print("Pillow in the Mac")'
	juicebox-ci down
	say "check passed"
}

[ $# -gt 0 ] || { sed -n '2,58p' "$0"; exit 2; }
stage=$1; shift
"$stage" "$@"
