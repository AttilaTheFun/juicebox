# A box: juicebox for someone without rights

juicebox needs rights to mount and to make namespaces. In a CI job's container it has them, as each job has a machine of its
own. Where many share one container, nobody gets them. There juicebox runs in a **box**: a sandbox that the engine makes on request,
from outside the container, and in which macOS boots once.

juicebox itself isn't a security barrier: the container or the box around it is. A box must only be given writable folders that it may
change, whatever their owner.

## What the box's maker provides

| | |
|---|---|
| Namespaces | user, mounts, processes, IPC, host name, network, and a tree of its own by `pivot_root` |
| Users | 0 and 501 swapped, groups 0 and 20 swapped, the rest as they are. The box's root is an ordinary user outside, and `tester`'s files are the container's root's |
| Folders to read | the system's, juicebox', and both of Apple's layers **with the box's owners** (a mount with `MOUNT_ATTR_IDMAP` and the same map) |
| Folders to write | `/work`, `/tmp`, `/var/tmp`, `/var/lib`, all in the box's own folder |
| `/proc` | its own, with the parts about the machine covered and `sys` only to read. Every mount is locked, so the box can't uncover them |
| A second process | the first of another process namespace, whose `/proc` is at `/run/box/second/proc`. It waits on the pipe `/run/box/start` for a program and its arguments, each ended by a zero byte, and becomes that program, once. What it writes is in `/run/box/second/log`. Its maker sets the namespace's `pid_max` to 100000, as macOS has no process ID above 99999; `darlingserver` does so only for a namespace it makes itself |
| Outside | `fs.inotify.max_user_instances` at 8192: the usual 128 end a desktop with a simulator |

The second process is there because the kernel refuses a new `/proc` to a namespace whose own has covered parts. macOS' `launchd` needs
one, so it's made together with the box, and `darlingserver --init-place` becomes `launchd` in it.

`tools/box/make-box.c` makes such a box for juicebox' own test. An engine has a program of its own.

## What juicebox does differently in a box

- Its overlay is mounted with `userxattr`, the only form a user namespace gets. That overlay can't rename a folder that is a lower
  layer's. The simulator's service does so with its runtime, so the runtime gets a mount of its own (`juicebox-ci up`).
- The files' owners aren't mapped a second time (`host_owners`), as the box's users do it already.
- One box, one boot. `juicebox-ci up` says so when the second process is used up.

## Layers

Nothing is written into Apple's folder, in a box or not (`tools/harness/layers.sh`):

| Variable | Holds | Default |
|---|---|---|
| `DPREFIX` | what this container's boots write | `~/.macos-prefix` |
| `PREPARED` | macOS as its first start left it, read-only | `/opt/apple/prepared/root` where it is, else none |
| `ROOT` | Apple's files, read-only | `/opt/apple/system/root` where it is, else `/root/macos2/root` |

A prefix becomes a prepared layer with `tools/image/overlay-marks.swift`, which gives contents to what the overlay had only marked.
With a file `disks` beside `boot.sh`, `juicebox-ci up` first compares each layer's `version` file with the one this juicebox was made for.

## The test

`tools/ci/box-test.sh`, as root, in both CI jobs, in the job's own container (the box beside the Swift packages' tests, with a copy of the prefix): a boot over the prepared layer, then one in a box, made in a container with the few
rights an agent has. Passed on 2026-12-30 on the plain kernel, desktop and simulator included.
