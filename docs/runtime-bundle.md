# The runtime bundle: juicebox's runtime as one relocatable directory

What rules_applejuice fetches as `applejuice.runtime(urls = …, sha256 = …)`: juicebox's release asset
`applejuice-runtime-<version>-linux-aarch64.tar.zst`. With it, a generic arm64 Linux container runs Xcode's own tools
in macOS's userland, with nothing of juicebox installed on the machine: Darling, applehost, the runtime's programs,
mtlvk with lavapipe, and every Linux library they load, glibc and its loader among them. `applejuice bundle` makes it
and `applejuice relocate` places it (runtime/Sources/RootKit/RuntimeBundle.swift).

## What is in it, and what isn't

Open-source code only (licenses/NOTICE.md in the bundle lists each part, its license and where its source is):

- `bin/`: `darling`, `darlingserver`, `mtlvk`, `applejuice`, `unxip`, `ajrun`, `dscbake`, blacktop's `ipsw`, ajd's
  sources and `disabled-jobs.json`;
- `libexec/darling/`: Darling's installed tree (mldr, applehost, iokitd, Darling's own libraries);
- `lib/`: the Linux programs' libraries from Ubuntu's packages, with Ubuntu's glibc and its loader;
- `lib/mldr/`: mldr's Ubuntu 24.04 (noble) glibc 2.39 (under 2.43 Apple's programs crashed or hung:
  tools/image/build-ci.sh) and the native libraries Darling's processes load (iokitd's X11);
- `share/vulkan/icd.d/lvp_icd.json`: the bundle's lavapipe (Mesa with mesa/lavapipe-like-metal.patch), which the boot
  gives mtlvk with none of the host's Vulkan layers;
- `licenses/`: each Ubuntu package's copyright file and its source on Launchpad, Mesa's, Darling's, juicebox's,
  metal2vulkan's, ipsw's, and mtlvk's crates (`mtlvk-crates.tsv`).

Never in it: any file of Apple's software (the user's xip and restore image stay theirs), and never the Mac GPU's
measured rcp/rsqrt tables (mesa/README.md: lavapipe works without them and says so).

## Relocation

Darling has its install prefix compiled in (its tree, mldr's interpreter, dyld's root). So the bundle is built with
Darling installed under a fixed-length placeholder prefix, every program's interpreter and library path pointing
there (patchelf), and `relocate.json` listing every file that holds the placeholder. After unpacking,

    lib/ld-linux-aarch64.so.1 --library-path lib bin/applejuice relocate .

(the bundle's own loader: nothing in it runs before this) rewrites the placeholder in place to a path of exactly its
length: the bundle's directory, then a directory of `_` that makes up the difference, which the bundle's contents
move into, a link to each left at the top. The compiled-in path is then a real, canonical path: dyld refused Darling's
tree as `DYLD_ROOT_PATH` with repeated slashes in it, and through a link (iokitd then found none of its libraries).
`relocated-prefix` (beside `bin/`) records it; the boot names Darling's tree by exactly that string in iokitd's job.
A path longer than the placeholder (196 bytes) is refused.

## Making one (an arm64 Ubuntu 26.04 machine, as root: a Nimbus `local/ci` lease)

1. Darling, at the commit build-darling.sh pins, under the placeholder (and applehost into it):

        P=/opt/applejuice-runtime-placeholder-$(printf 'x%.0s' $(seq 1 160))
        DARLING_PREFIX=$P bash build-darling.sh
        bash build-applehost.sh ~/darling-juicebox "$P/libexec/darling/usr/libexec/darling/applehost"

2. Mesa 26.2.4 with mesa/lavapipe-like-metal.patch, installed at `/opt/juicebox-mesa` (mesa/README.md);
3. mtlvk (`cargo build --release --locked` in mtlvk/), the runtime's programs
   (`swift build -c release --static-swift-stdlib` in runtime/), and blacktop's ipsw 3.1.752 (its linux_arm64
   release, sha256 306c20b31d7478b7154cd27209603fbd4fb0bab28025226fa946f66ac1a3376d);
4. noble's `ld-linux-aarch64.so.1`, `libc.so.6` and `libm.so.6` in a directory (the CI image's `/opt/darling-glibc`);
5. the bundle, in the placeholder, then the asset:

        B=$(cd runtime && swift build -c release --static-swift-stdlib --show-bin-path)
        $B/applejuice bundle "$P" --mtlvk mtlvk/target/release/mtlvk --mesa /opt/juicebox-mesa \
          --mesa-source <mesa-26.2.4> --mldr-glibc /opt/darling-glibc --mtlvk-manifest mtlvk/Cargo.toml \
          --license juicebox.LICENSE=LICENSE --license darling.LICENSE=<darling>/LICENSE \
          --license metal2vulkan.LICENSE=<metal2vulkan>/LICENSE --license ipsw.LICENSE=<ipsw>/LICENSE \
          $B/applejuice $B/unxip $B/ajrun $B/dscbake <ipsw>/ipsw \
          runtime/launcher/ajd.c runtime/launcher/ajd_request.h tools/harness/disabled-jobs.json
        (cd "$P" && tar --sort=name --mtime=@0 --owner=0 --group=0 --numeric-owner -cf - .) | zstd -19 -T8 > applejuice-runtime.tar.zst

The bundle can be made again over the same prefix (its libraries are taken from the system each time).

## Checked (2026-12-18, a Nimbus lease)

The bundle (246 MB compressed) unpacked at another path and relocated: every Linux program's libraries resolve
inside it. With the machine's own Darling, mldr glibc and Mesa moved away, rules_applejuice's `examples/ios_app`
fetched it by `file://` URL, booted macOS from it, and built `HelloJuice.ipa` byte for byte the Mac's
(`HelloJuice_is_the_macs`). Visor's Icon Composer icon, rendered by Xcode's actool on the bundle's mtlvk and lavapipe
without the Mac's tables, differs from Xcode's on a Mac VM in 54 of 14,400 pixels at 120 px and 2,846 of 1,048,576
at 1024 px (by one, a few by two): rules_applejuice's docs/known-differences.md.

Not yet: trimming Darling's tree to what a boot opens (75 files, 39 MB, of its 683 MB), and the boot in a generic
container (Docker with root mode's flags) rather than on the lease itself.
