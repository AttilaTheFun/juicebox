#!/bin/bash
# Darling for juicebox, built from AttilaTheFun's forks: juicebox's changes to Darling are commits there (each fork's
# `juicebox` branch: darlinghq's commit, x86Sim's fork merged, agent-sim's arm64 port, then juicebox's own;
# docs/darling-forks.md), pinned here by the superproject's commit. Then mtlvk, the GPU's host (x86Sim's, in mtlvk/ here),
# with AttilaTheFun/metal2vulkan at the commit mtlvk/Cargo.toml pins. Nothing of agent-sim's or x86Sim's repository is
# needed. Re-runnable: a checkout at another pin is moved to this one and built again (ninja builds what changed); one
# at this pin, built, is left.
#   build-darling.sh [darling checkout, default ~/darling-juicebox]
# DARLING_PREFIX: where it is installed (default /usr/local; a runtime bundle's placeholder: docs/runtime-bundle.md)
# Run as root on arm64 Linux (Ubuntu 24.04 or 26.04): a fresh machine gets its packages first. JOBS: parallel jobs.
set -Eeuo pipefail
DARLING_PIN=507ed1de5e471830b5477fbba66704b5b7370989   # AttilaTheFun/darling, branch juicebox-pins
D=${1:-$HOME/darling-juicebox}
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
JOBS=${JOBS:-$(nproc)}
log() { printf '\n==> %s\n' "$*"; }
die() { printf 'build-darling.sh: %s\n' "$*" >&2; exit 1; }
# A connection that stands still ends after a minute under 1,000 bytes a second (git has no such limit by itself), and the
# download is tried again, three times in all.
export GIT_HTTP_LOW_SPEED_LIMIT=1000 GIT_HTTP_LOW_SPEED_TIME=${STALLED_AFTER:-60}
download() {   # download <what it is> <command> [arguments]
	local what=$1 try; shift
	for try in 1 2 3; do
		"$@" && return 0
		[ "$try" = 3 ] || { printf 'build-darling.sh: %s: the download failed, try %s of 3; again in 10 s\n' "$what" "$try" >&2; sleep 10; }
	done
	die "$what: the download failed three times"
}
[ "$(uname -m)" = aarch64 ] || die "arm64 Linux only (juicebox runs Apple's arm64 userland natively)"
[ "$(id -u)" = 0 ] || die "run as root (Darling's prefix and its namespaces)"

# Packages (agent-sim's list for building Darling, which this replaces), only where something is missing
if ! command -v cmake > /dev/null || ! command -v ninja > /dev/null || ! command -v clang > /dev/null || ! command -v git-lfs > /dev/null; then
	log "Packages"
	export DEBIAN_FRONTEND=noninteractive
	apt-get update -q
	apt-get install -y -q --no-install-recommends ca-certificates git git-lfs curl xz-utils file python3 iproute2 \
		cmake ninja-build automake autoconf bison flex pkg-config clang lld llvm-dev libc++-dev \
		libfuse-dev libudev-dev libcairo2-dev libgl1-mesa-dev libglu1-mesa-dev libtiff5-dev libfreetype6-dev \
		libelf-dev libxml2-dev libegl1-mesa-dev libfontconfig1-dev libbsd-dev libxrandr-dev libxcursor-dev \
		libgif-dev libavutil-dev libpulse-dev libavformat-dev libavcodec-dev libswresample-dev libdbus-1-dev \
		libxkbfile-dev libssl-dev libstdc++-12-dev libcap2-bin libvulkan-dev libxkbcommon-dev libcap-dev \
		libbz2-dev zlib1g-dev libxi-dev libxext-dev libxfixes-dev libxrender-dev libxtst-dev \
		mesa-vulkan-drivers python3-pil cpio unzip zstd
fi

log "Darling at ${DARLING_PIN:0:12}"
if [ ! -d "$D/.git" ]; then
	download "Darling's repository" git clone -q https://github.com/AttilaTheFun/darling.git "$D"
fi
if [ "$(git -C "$D" rev-parse HEAD)" != "$DARLING_PIN" ]; then
	download "Darling's pinned commit" git -C "$D" fetch -q origin juicebox-pins
	git -C "$D" checkout -q "$DARLING_PIN"
fi
git -C "$D" submodule sync -q --recursive
download "Darling's submodules" git -C "$D" submodule update -q --init --recursive --jobs 16
# (ICU's data and other large files are Git LFS objects: without git-lfs the checkout holds their pointers)
git lfs install > /dev/null
git -C "$D" submodule foreach -q --recursive 'git lfs pull > /dev/null 2>&1 || true'
mkdir -p "$D/build"
# (with no swiftc on PATH: Darling's CMake builds its Swift CryptoKit when it finds one, which Swift 6.4 fails to compile)
NO_SWIFT_PATH=$(printf '%s\n' "$PATH" | tr ':' '\n' | while read -r p; do [ -x "$p/swiftc" ] || printf '%s:' "$p"; done)
(export PATH="${NO_SWIFT_PATH%:}" && cd "$D/build" &&
	# (every time, so that a build directory made before a change of these takes it; the host tests of darlingserver
	# and mldr do not build with juicebox's changes yet: docs/darling-forks.md)
	cmake .. -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DTARGET_ARM64=ON \
		-DDSERVER_TESTS=OFF -DMLDR_TESTS=OFF -DCMAKE_INSTALL_PREFIX="${DARLING_PREFIX:-/usr/local}" > /dev/null &&
	# (twice: Ruby's bundles link against CFNetwork, which the build does not wait for; the second run finishes them)
	{ ninja -j "$JOBS" -k 0 || ninja -j "$JOBS"; } && ninja install > /dev/null)

M2V=$(sed -n 's/.*AttilaTheFun\/metal2vulkan", rev = "\([0-9a-f]*\)".*/\1/p' "$HERE/mtlvk/Cargo.toml" | head -1)
log "mtlvk, with metal2vulkan at ${M2V:0:12}"
command -v cargo > /dev/null || [ -x "$HOME/.cargo/bin/cargo" ] || die "no cargo: install Rust (rustup) first"
export PATH="$HOME/.cargo/bin:$PATH"
# (cargo takes the whole history of a git dependency: 376 MB for metal2vulkan, where the pinned commit alone is 47. A CI run
# had spent 18 minutes on it, at 125 kB/s, when it was cancelled. cargo has no stable setting for this, so it fetches with
# a git that adds --depth=1; it then finds the same commit as ever, which --locked checks)
GIT_FOR_CARGO=$(mktemp -d) && export GIT_REAL=$(command -v git)
cat > "$GIT_FOR_CARGO/git" <<'SHALLOW'
#!/bin/bash
args=(); for a; do args+=("$a"); [ "$a" != fetch ] || args+=(--depth=1); done
exec "$GIT_REAL" "${args[@]}"
SHALLOW
chmod 755 "$GIT_FOR_CARGO/git"
download "metal2vulkan and mtlvk's crates" env PATH="$GIT_FOR_CARGO:$PATH" CARGO_NET_GIT_FETCH_WITH_CLI=true \
	cargo fetch --locked -q --manifest-path "$HERE/mtlvk/Cargo.toml" --target aarch64-unknown-linux-gnu
rm -rf "$GIT_FOR_CARGO"
# (from here on nothing is downloaded: --offline)
echo "metal2vulkan: commit ${M2V:0:12}, $(du -sm "${CARGO_HOME:-$HOME/.cargo}"/git/db/metal2vulkan-* | awk '{ n += $1 } END { print n }') MB in cargo's store"
(cd "$HERE/mtlvk" && cargo build --release --locked --offline -q)
# The volumes of disk images (disk-images/, Swift: the machine's own, or where the CI image has it)
SWIFTC=$(command -v swiftc || echo /opt/swift/usr/bin/swiftc)
if [ -x "$SWIFTC" ]; then
	"$SWIFTC" -swift-version 6 -O -static-stdlib "$HERE"/disk-images/*.swift -o "$HERE/disk-images/disk-images"
else
	echo "build-darling.sh: no swiftc: disk images will attach, and their volumes won't mount" >&2
fi
echo "build-darling.sh: done (Darling ${DARLING_PIN:0:12}, metal2vulkan ${M2V:0:12})"
