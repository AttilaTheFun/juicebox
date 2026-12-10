# The edit every patch script (patch-crash.py, patch-guest-safety.py, patch-tracing.py) makes to Darling's sources:
# a text replaced by this version's, once, and a tree that an earlier version of the script patched brought up to
# this one.
#
# An image's tree keeps what the script that patched it wrote, and install.sh runs the scripts again on it: an edit
# whose text has changed since would find its old version there. Each edit lists the versions it may find (`earlier`,
# the new text as an earlier version of the script wrote it) and replaces them with this one. An edit with a version it
# does not know fails, rather than being skipped (its fix would be missing from the build without a word) or made a
# second time beside the first.
#
#   edit(path, old, new)                         old -> new, once (count=n: where old is n times)
#   edit(path, old, new, earlier=[text, ...])    ... or an earlier version of new -> new
#   edit(path, old, new, marker="...")           ... and fail if marker is there without new or an earlier version:
#                                                    a version this script does not list
#
# Done when new is in the file. When an edit's new text changes, its text before the change goes in its `earlier`
# (with its marker, if it had none: a text only this edit writes), and stays there as long as images patched by that
# version are in use.
#
# Not on it yet: patch-kernel.py and patch-pid-reuse.py (each one block behind one marker) and install.sh's own edits.
# When one of those changes, it moves to edit() here, with its text before the change as `earlier`.
import sys


def edit(path, old, new, earlier=(), marker=None, count=1, script=None):
    script = script or sys.argv[0]
    s = open(path).read()
    # applied already (for a deletion: the old text is gone)
    if (new and new in s) or (not new and old not in s):
        return "done"
    for text in earlier:
        if text and s.count(text) == count:
            open(path, "w").write(s.replace(text, new))
            return "upgraded"
    if marker and marker in s:
        sys.exit(f"{script}: {path}: an edit is there ({marker!r}) in a version this script does not know: list it "
                 f"in that edit's earlier texts")
    if s.count(old) != count:
        sys.exit(f"{script}: {path}: expected {count} of {old[:60]!r}, found {s.count(old)}")
    open(path, "w").write(s.replace(old, new))
    return "applied"

