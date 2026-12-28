# Metal test programs

Small programs that ask the GPU for something and say what came back, for finding which path loses pixels. Each
builds with Xcode's clang inside a booted system, for the Mac side and (the first two) for the iOS simulator.

| Program | What it checks |
|---|---|
| `readback.m` | a texture cleared to red by the GPU, read back ten ways: `getBytes`, a copy to a buffer, a copy to another texture, with mipmap levels, after a multisample resolve, over a buffer; with `READBACK_ALL=1` also heaps and an IOSurface (Mac side only) |
| `surf.m` | a texture over an IOSurface, cleared to red: the surface's own bytes, and `getBytes` |
| `metallayer.m` (+ `MetalLayer.app/Info.plist`) | an app for the simulator whose window is a Metal layer presenting green frames, under a red UIKit bar on blue: whether another process's Metal layer is composited (and whether an app installs and launches at all) |
| `buffers-freed.m` | whether freed buffers' and textures' memory leaves the process (thousands made and freed), and that copies are still right after |
| `heap.m` | what the device says a texture takes in a heap, and heaps of every kind with a texture and a buffer in each |
| `own-memory.m` | buffers over the program's own memory (`newBufferWithBytesNoCopy`, every buffer of a simulated device): whether the GPU's results are there when the program hears it is done, stay, and leave what the program writes beside them alone |
| `texture-levels.swift` | every mipmap level and slice of a texture that the program fills, the GPU makes or draws, and one filled again after the GPU drew into it; the level a sampler takes, its comparison and its border color. It exits with the number of wrong answers |

```sh
# in the boot script, as the logged-in user (see the README's boot step); DEVELOPER_DIR set to Xcode's
xcrun clang -fobjc-arc -Wno-deprecated-declarations -framework Metal -framework Foundation -framework IOSurface -o readback readback.m
./readback

# for a booted simulator: its output does not come back through simctl, so it goes to a file
xcrun -sdk iphonesimulator clang -target arm64-apple-ios18.0-simulator -fobjc-arc -Wno-deprecated-declarations \
  -framework Metal -framework Foundation -framework IOSurface -o surf-sim surf.m
SIMCTL_CHILD_READBACK_OUT=/Users/tester/surf.out xcrun simctl spawn booted "$PWD/surf-sim"; cat /Users/tester/surf.out
```

```sh
# the app: built into its bundle, signed ad hoc, installed and launched in a booted device
xcrun -sdk iphonesimulator clang -target arm64-apple-ios18.0-simulator -fobjc-arc -Wno-deprecated-declarations \
  -framework UIKit -framework Metal -framework QuartzCore -framework CoreGraphics -framework Foundation \
  -o MetalLayer.app/MetalLayer metallayer.m && codesign -f -s - MetalLayer.app
xcrun simctl install booted MetalLayer.app && xcrun simctl launch booted dev.juicebox.metallayer
sleep 60; xcrun simctl io booted screenshot metallayer.png    # blue, a red bar, green in the middle
```

Every line should say RED. What they found on 2026-12-03 and 04: sizes of heap textures unanswered (heap.m), a
mipmapped texture and every copy to a buffer reading zeros in the simulator (readback.m), an IOSurface's memory
reaching the simulator's processes as a snapshot (surf.m, and with it the simulator's app icons). A black middle in metallayer's
screenshot was mtlvk's VRAM render target made unreadable by the app's own usage
(`patches/mtlvk-vram-target-read.patch`); an install
refused with INVALID_CONTAINER_OBJECT was the platform every process was said to have.
