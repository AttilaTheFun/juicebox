# patchedit.py's edit, on scratch files: applied, done on a second run, brought up from an earlier version, a
# version it does not know refused, counted edits, deletions.   python3 tools/harness/patchedit-test.py
import os, sys, tempfile, subprocess
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..'))
import patchedit
d = tempfile.mkdtemp(); f = os.path.join(d, 'a.c')
def put(t): open(f, 'w').write(t)
def get(): return open(f).read()
def fails(fn):
    try: fn(); return False
    except SystemExit: return True
put("A\nB\n");            assert patchedit.edit(f, "A\n", "A\nX2\n") == "applied" and get() == "A\nX2\nB\n"
assert patchedit.edit(f, "A\n", "A\nX2\n") == "done" and get() == "A\nX2\nB\n"           # second run: nothing
put("A\nX1\nB\n");        assert patchedit.edit(f, "A\n", "A\nX2\n", earlier=["A\nX1\n"]) == "upgraded" and get() == "A\nX2\nB\n"
put("A\nX0\nB\n");        assert fails(lambda: patchedit.edit(f, "A\n", "A\nX2\n", earlier=["A\nX1\n"], marker="X"))  # unknown version
assert get() == "A\nX0\nB\n"
put("A\nB\n");            assert fails(lambda: patchedit.edit(f, "Q\n", "Q\nX\n"))                                  # anchor gone
put("A\nA\nA\nA\n");      assert patchedit.edit(f, "A\n", "A\nY\n", count=4) == "applied" and get().count("Y") == 4
put("A\nZ\nA\nZ\n");      assert patchedit.edit(f, "A\n", "A\nY\n", earlier=["A\nZ\n"], count=2) == "upgraded" and get() == "A\nY\nA\nY\n"
put("A\nB\n");            assert patchedit.edit(f, "B\n", "") == "applied" and get() == "A\n"                       # deletion
assert patchedit.edit(f, "B\n", "") == "done"
print("patchedit: all right")
