# the user's wallpaper choice set to a still picture (the default is a video, which is not drawn yet)
import plistlib, glob
for p in glob.glob("/root/.macos-prefix/Users/tester/Library/Application Support/com.apple.wallpaper/Store/Index.plist"):
    d = plistlib.load(open(p, "rb"))
    conf = plistlib.dumps({"type": "imageFile", "url": {"relative": "file:///System/Library/Wallpapers/.default/DefaultAerial.jpg"}}, fmt=plistlib.FMT_BINARY)
    n = 0
    def walk(x):
        global n
        if isinstance(x, dict):
            if "Provider" in x and "Configuration" in x:
                x["Provider"] = "com.apple.wallpaper.choice.image"; x["Configuration"] = conf; n += 1
            for v in x.values(): walk(v)
        elif isinstance(x, list):
            for v in x: walk(v)
    walk(d); plistlib.dump(d, open(p, "wb"), fmt=plistlib.FMT_BINARY); print(p, n, "choices set")
