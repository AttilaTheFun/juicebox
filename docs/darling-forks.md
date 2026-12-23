# Darling, from AttilaTheFun's forks

juicebox runs on Darling (mldr, the emulation in libsystem_kernel, darlingserver, iokitd) with changes of its own,
and on mtlvk, x86Sim's Metal-on-Vulkan host, which links metal2vulkan. Since 2026-12-10 those changes are commits in
Logan's forks, not edits made to a checkout at install time. `build-darling.sh` clones and builds them at the commits
it pins. juicebox's only dependencies are these forks: Darling's (tracking darlinghq) and metal2vulkan's (tracking
steelbrain/metal2vulkan, the original; x86Sim's is a fork of it). What juicebox needs of x86Sim's work is ported onto
them as commits that keep their authors, and offered upstream.

## Where things are

| | repository, branch | what is on it |
|---|---|---|
| Darling (the top level) | AttilaTheFun/darling, `juicebox-pins` | darlinghq's `master` at agent-sim's pin, x86Sim's fork merged, agent-sim's arm64 port, juicebox's commits; its `.gitmodules` points the ten submodules below at AttilaTheFun's forks (relative URLs, branch `juicebox`) and every other one at darlinghq's (absolute URLs, darlinghq's commits) |
| xnu, darlingserver, libkqueue, iokitd, dyld, libplatform, libpthread, libunwind, sqlite, libnetwork | AttilaTheFun/darling-xnu, AttilaTheFun/darlingserver, AttilaTheFun/darling-<name>, `juicebox` | the same layers, each: darlinghq's commit agent-sim pinned (patches/darling-arm64/BASE.txt), a merge of x86Sim's fork (x86sim/<repo>, its `x86sim` branch; history kept, conflicts resolved as agent-sim did), "agent-sim: the arm64 port", then juicebox's |
| mtlvk | juicebox's `mtlvk/` | x86Sim's mtlvk (linux/mtlvk at AttilaTheFun/x86sim 06a604d523fc, with juicebox's two fixes), taken in on 2026-12-10; `mtlvk/NOTICE` |
| metal2vulkan | AttilaTheFun/metal2vulkan, `juicebox-steelbrain` | steelbrain/metal2vulkan's `master`, nothing of ours on it: `Device::forget_idle_contents`, what mtlvk needed of x86Sim's fork, is upstream since steelbrain/metal2vulkan#45 (designgears' commits, sent by Upstream, merged 2026-12-11). `mtlvk/Cargo.toml` pins the commit; a change of ours would go on a branch of the fork, then upstream |

agent-sim is no longer needed to build juicebox; its tree was the starting point, and its arm64 port is a commit in
each fork.

## Not yet

darlingserver's host tests (x86Sim's, `tests/`) and mldr's segment-mapping test do not build with juicebox's changes:
their stand-ins lack what the changed server uses. `build-darling.sh` leaves them out (`-DDSERVER_TESTS=OFF
-DMLDR_TESTS=OFF`, switches juicebox's commits add); bringing them up to date is owed, and a fix sent upstream should
build them.

## Changing Darling

1. Make the change as a commit on the fork's `juicebox` branch (one fix per commit, a message that says what failed
   without it and how it was measured), and push it.
2. Commit the new submodule pointer on AttilaTheFun/darling's `juicebox-pins` (a submodule's change) and push it.
3. Put `juicebox-pins`' new commit in `build-darling.sh` (`DARLING_PIN`) in a juicebox pull request, tested as before
   (`tools/harness/setup.sh` then `regression.sh`).

### Rebuilding it on a lease (a CI image's container)

To try a change on a `local/ci` lease before it's pinned, rebuild in the image's tree as its recipe builds it. The
image's build differs from a plain `install.sh` in three ways, and missing any of them looks like a bug in the change:

- **The recipe's environment**: `PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin:$HOME/.cargo/bin
  CC=/usr/bin/clang CXX=/usr/bin/clang++` (Ubuntu's clang, not another on the PATH). An `install.sh` from scratch
  takes 6–10 minutes; after that, `ninja -j 8 && ninja install` in the build directory takes seconds for one file.
- **mldr on noble's glibc, again after every `ninja install`**, which puts back the one linked against the
  container's: `patchelf --set-interpreter /opt/darling-glibc/ld-linux-aarch64.so.1 --set-rpath /opt/darling-glibc
  /usr/local/libexec/darling/usr/libexec/darling/mldr` (`tools/image/build-ci.sh`). Without it the Mac boots into
  crash loops (opendirectoryd, fseventsd, WindowServer) and `sudo` doesn't know `tester`.
- **applehost, again after any change to libsystem_kernel's emulation or darlingserver's calls**: it links the
  emulation's objects into itself (`build-applehost.sh <darling tree>`), so a rebuilt `libsystem_kernel.dylib`
  alone changes nothing for Apple's programs.

metal2vulkan the same way: a commit on a branch of AttilaTheFun/metal2vulkan (the bot cannot push its `master`), then its commit in `mtlvk/Cargo.toml`
(both crates' `rev`, and `cargo update -p metal2vulkan -p metal2vulkan-runtime` for `Cargo.lock`) in a juicebox pull
request. mtlvk itself is juicebox's code now: change it here.

A fix that upstream should have goes from a branch of its own, one commit on the darlinghq repository's current
default branch with a test where one fits; the Upstream session files it as Logan (darlinghq for Darling's own code,
x86Sim for code only x86Sim's fork has; steelbrain/metal2vulkan for metal2vulkan's).

## Linux signals juicebox keeps for itself

A Mac program never sees these. Nothing outside may send them to a Mac process, and nothing new in the forks may take
one of them (`sigexc.h` in darling-xnu names the first four).

| signal | what for |
|---|---|
| SIGRTMIN | darlingserver suspends a thread, or interrupts its wait to cancel it |
| SIGRTMIN+1 | darlingserver has the process make a call for it (S2C) |
| SIGRTMIN+2 | a debugger's stop (PT_ATTACHEXC) |
| SIGRTMIN+3 | another thread closes the descriptor this one waits on (`fd_wait.c`) |
| SIGSYS | a program's own system calls (`svc #0x80`), from the seccomp filter to applehost |

## What became of the patch scripts

Each step that install.sh took at 698e03a004b9 is one commit in each fork it changed. Why each change is there is said in
the scripts at that commit (and their pull requests), and in these docs:

| step (juicebox 698e03a004b9) | commits |
|---|---|
| install.sh's own edits (patch-kernel.py's among them) | darling 7e0a325e9, xnu c3321034, darlingserver c0029c0, libkqueue da2f845, iokitd a030a3f, dyld f0c1afb |
| patch-tracing.py | xnu cad3573d, darlingserver 6c1020c |
| patch-pid-reuse.py | darlingserver fa3f6ef |
| patch-crash.py | xnu 258be2b0, darlingserver 6f08a20 |
| patch-guest-safety.py | darlingserver 137069a |
| patches/mtlvk-*.patch | x86sim ff7e6717, 06a604d5 |

iokitd's `AppleServices.mm` and `MetalHost.h`, and darlingserver's lock check (`src/juicebox-lockcheck.cpp`), now
live in those forks too; `darlingserver/tsan.py`'s changes (built only with `-DJUICEBOX_TSAN=ON`) are in
darlingserver's install.sh commit.
