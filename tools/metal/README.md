# Metal test programs

Small programs that ask the GPU for something and say what came back, for finding which path loses pixels. Each
builds with Xcode's clang inside a booted system, for the Mac side and (the first two) for the iOS simulator.

| Program | What it checks |
|---|---|
| `readback.m` | a texture cleared to red by the GPU, read back ten ways: `getBytes`, a copy to a buffer, a copy to another texture, with mipmap levels, after a multisample resolve, over a buffer; with `READBACK_ALL=1` also heaps and an IOSurface (Mac side only) |
| `surf.m` | a texture over an IOSurface, cleared to red: the surface's own bytes, and `getBytes` |
| `heap.m` | what the device says a texture takes in a heap, and heaps of every kind with a texture and a buffer in each |

```sh
# in the boot script, as the logged-in user (see the README's boot step); DEVELOPER_DIR set to Xcode's
xcrun clang -fobjc-arc -Wno-deprecated-declarations -framework Metal -framework Foundation -framework IOSurface -o readback readback.m
./readback

# for a booted simulator: its output does not come back through simctl, so it goes to a file
xcrun -sdk iphonesimulator clang -target arm64-apple-ios18.0-simulator -fobjc-arc -Wno-deprecated-declarations \
  -framework Metal -framework Foundation -framework IOSurface -o surf-sim surf.m
SIMCTL_CHILD_READBACK_OUT=/Users/tester/surf.out xcrun simctl spawn booted "$PWD/surf-sim"; cat /Users/tester/surf.out
```

Every line should say RED. What they found on 2026-12-03 and 04: sizes of heap textures unanswered (heap.m), a
mipmapped texture and every copy to a buffer reading zeros in the simulator (readback.m), an IOSurface's memory
reaching the simulator's processes as a snapshot (surf.m, and with it the simulator's app icons).
